// SPDX-License-Identifier: GPL-3.0-or-later
//! Device verification: emoji, or a QR code one device shows and the
//! other scans. (part of `impl Core`, split out of core.rs; the items it
//! uses live there)

use super::*;
use matrix_sdk::encryption::verification::QrVerificationData;
use matrix_sdk::ruma::events::key::verification::VerificationMethod;
use matrix_sdk::ruma::serde::Raw;

/// What Rustrx offers in every request and answer: emoji, showing a code,
/// scanning one (it has the camera), and the step that follows a scan.
/// The SDK's own default leaves scanning out.
fn our_methods() -> Vec<VerificationMethod> {
    vec![VerificationMethod::SasV1, VerificationMethod::QrCodeShowV1, VerificationMethod::QrCodeScanV1,
         VerificationMethod::ReciprocateV1]
}

/// The QR ways open with the other side's methods: (we show, they scan),
/// (they show, we scan). Each needs the reciprocate step on their side.
fn qr_ways(theirs: &[VerificationMethod]) -> (bool, bool) {
    let reciprocate = theirs.contains(&VerificationMethod::ReciprocateV1);
    (reciprocate && theirs.contains(&VerificationMethod::QrCodeScanV1),
     reciprocate && theirs.contains(&VerificationMethod::QrCodeShowV1))
}

/// A scanned code (base64 of its bytes, as the UI sends it) as a
/// verification code; anything else (a login code, a link) is refused.
fn verification_code(data: &str) -> Result<QrVerificationData> {
    let bytes = matrix_sdk_base::crypto::vodozemac::base64_decode(data.trim().trim_end_matches('='))
        .map_err(|e| anyhow!("not base64: {e}"))?;
    QrVerificationData::from_bytes(bytes).map_err(|e| anyhow!("not a verification code: {e}"))
}

/// A scanned code for this verification (`flow`); a login code, a link
/// or another verification's code is an error, which the camera page
/// says before it looks again.
fn code_for_flow(flow: &str, data: &str) -> Result<QrVerificationData> {
    let code = verification_code(data)?;
    if code.flow_id() != flow {
        bail!("this code belongs to another verification");
    }
    Ok(code)
}

/// The error text the camera page knows a code with the wrong keys by
/// (the author, 12-02: its own text). The code is this verification's,
/// but the keys in it are not the ones the other device has: a different
/// device, or someone pretending to be it. The SDK does not cancel then.
pub(crate) const KEYS_MISMATCH: &str = "keys-mismatch: the code's keys are not the other device's";

/// A scan refused for its keys, as the marker above; other refusals keep
/// the SDK's own text.
fn scan_refusal(e: &matrix_sdk::Error) -> Option<&'static str> {
    match e {
        matrix_sdk::Error::QrCodeScanError(s)
            if matches!(**s, matrix_sdk_base::crypto::ScanError::KeyMismatch { .. }) => Some(KEYS_MISMATCH),
        _ => None,
    }
}

/// A QR verification's state for the log.
fn qr_state_name(state: &QrVerificationState) -> &'static str {
    match state {
        QrVerificationState::Started => "started",
        QrVerificationState::Scanned => "scanned",
        QrVerificationState::Confirmed => "confirmed",
        QrVerificationState::Reciprocated => "reciprocated",
        QrVerificationState::Done { .. } => "done",
        QrVerificationState::Cancelled(_) => "cancelled",
    }
}

/// An emoji comparison's state for the log, without its contents.
fn sas_state_name(state: &SasState) -> &'static str {
    match state {
        SasState::Created { .. } => "created",
        SasState::Started { .. } => "started",
        SasState::Accepted { .. } => "accepted",
        SasState::KeysExchanged { .. } => "keys_exchanged",
        SasState::Confirmed => "confirmed",
        SasState::Done { .. } => "done",
        SasState::Cancelled(_) => "cancelled",
    }
}

/// Whether to agree to an emoji comparison in this state: Started is only
/// ever the other side's start (one of ours begins as Created), whoever
/// sent the request. `we_started` is the request's, which the SDK hands
/// on to the comparison; it says nothing about who started that. Asking
/// for it left dodoradio's verifications from Rustrx on Beeper waiting
/// (11-21): Rustrx requested and started, the other device's start
/// crossed it and replaced it (its device ID sorts first), and nobody
/// accepted that one.
fn accepts_their_start(state: &SasState, _we_started: bool) -> bool {
    matches!(state, SasState::Started { .. })
}

/// A request's state for the log, without its contents.
fn request_state_name(state: &VerificationRequestState) -> &'static str {
    match state {
        VerificationRequestState::Created { .. } => "created",
        VerificationRequestState::Requested { .. } => "requested",
        VerificationRequestState::Ready { .. } => "ready",
        VerificationRequestState::Transitioned { .. } => "transitioned",
        VerificationRequestState::Done => "done",
        VerificationRequestState::Cancelled(_) => "cancelled",
    }
}

/// The sender and event id of an in-room verification request, read from
/// the raw message without deserializing it whole.
fn verification_request_of(raw: &Raw<OriginalSyncRoomMessageEvent>) -> Option<(OwnedUserId, String)> {
    #[derive(Deserialize)]
    struct Content {
        msgtype: Option<String>,
    }
    if raw.get_field::<String>("type").ok().flatten().as_deref() != Some("m.room.message") {
        return None;
    }
    let content = raw.get_field::<Content>("content").ok().flatten()?;
    if content.msgtype.as_deref() != Some("m.key.verification.request") {
        return None;
    }
    let sender = OwnedUserId::try_from(raw.get_field::<String>("sender").ok().flatten()?).ok()?;
    Some((sender, raw.get_field::<String>("event_id").ok().flatten()?))
}

impl Core {
    /// Incoming verification requests, to-device and in-room.
    pub(crate) fn install_handlers(&'static self, client: &Client) {
        client.add_event_handler(move |ev: ToDeviceKeyVerificationRequestEvent, client: Client| async move {
            // spawned: a handler that awaits the whole flow would hold up the sync
            if let Some(req) = client
                .encryption()
                .get_verification_request(&ev.sender, ev.content.transaction_id.as_str())
                .await
            {
                let core = self;
                core.spawn_login_task(core.watch_request(req)).await;
            }
        });
        // raw: every m.room.message of every sync comes here, and only a
        // request is worth deserializing (the SDK reads it itself)
        client.add_event_handler(move |raw: Raw<OriginalSyncRoomMessageEvent>, client: Client| async move {
            let Some((sender, event_id)) = verification_request_of(&raw) else { return };
            if let Some(req) = client.encryption().get_verification_request(&sender, &event_id).await {
                let core = self;
                core.spawn_login_task(core.watch_request(req)).await;
            }
        });
    }

    /// A user's display name from their profile, if it comes quickly.
    async fn profile_name(&self, user: &UserId) -> Option<String> {
        let client = self.client().await.ok()?;
        let profile = tokio::time::timeout(VERIFY_NAME_TIMEOUT, client.account().fetch_user_profile_of(user)).await.ok()?.ok()?;
        profile.get("displayname").and_then(Value::as_str).map(str::trim).filter(|n| !n.is_empty()).map(str::to_owned)
    }

    pub(crate) fn request_json(req: &VerificationRequest, state: &str, extra: Value) -> Value {
        let mut v = json!({
            "ev": "verification",
            "flow_id": req.flow_id(),
            "state": state,
            "other_user": req.other_user_id().as_str(),
            "we_started": req.we_started(),
            "self_verification": req.is_self_verification(),
        });
        if let (Value::Object(o), Value::Object(e)) = (&mut v, extra) {
            o.extend(e);
        }
        v
    }

    pub(crate) async fn watch_request(&'static self, req: VerificationRequest) {
        let flow = req.flow_id().to_owned();
        {
            let mut st = self.state.lock().await;
            if st.requests.contains_key(&flow) {
                return;
            }
            st.requests.insert(flow.clone(), req.clone());
        }
        let mut changes = req.changes();
        let mut current = Some(req.state());
        loop {
            let Some(state) = current.take() else { break };
            tracing::info!(%flow, we_started = req.we_started(), state = request_state_name(&state), "verification");
            let done = match &state {
                VerificationRequestState::Created { .. } => {
                    self.emit(Self::request_json(&req, "created", json!({})));
                    false
                }
                VerificationRequestState::Requested { other_device_data, .. } => {
                    // another person's request names them by their profile
                    // name beside their user ID (audit NET-6), not only by a
                    // device name they chose
                    let name = if req.is_self_verification() { None } else { self.profile_name(req.other_user_id()).await };
                    self.emit(Self::request_json(
                        &req,
                        "requested",
                        json!({"other_device": other_device_data.device_id().as_str(),
                               "other_device_name": other_device_data.display_name(),
                               "other_user_name": name}),
                    ));
                    false
                }
                VerificationRequestState::Ready { other_device_data, their_methods, .. } => {
                    let (qr_show, qr_scan) = qr_ways(their_methods);
                    self.emit(Self::request_json(
                        &req,
                        "ready",
                        json!({"other_device": other_device_data.device_id().as_str(),
                               "other_device_name": other_device_data.display_name(),
                               "qr_show": qr_show, "qr_scan": qr_scan}),
                    ));
                    // The requester drives the SAS flow; the other side waits.
                    // Where a QR code works either way, the page offers it
                    // beside the emoji and the user picks
                    if req.we_started() && !qr_show && !qr_scan {
                        if let Err(e) = req.start_sas().await {
                            self.error("verification_start_sas", &anyhow!("{e}"));
                        }
                    }
                    false
                }
                VerificationRequestState::Transitioned { verification } => {
                    if let Some(sas) = verification.clone().sas() {
                        self.emit(Self::request_json(&req, "sas", json!({})));
                        let mut st = self.state.lock().await;
                        // the emoji after a code was shown: that code's
                        // watch would only speak over the comparison
                        if let Some((_, old)) = st.qr.remove(&flow) {
                            old.abort();
                        }
                        st.sas.insert(flow.clone(), sas.clone());
                        st.login_tasks.push(self.rt.spawn(self.watch_sas(flow.clone(), sas)));
                    } else if let Some(qr) = verification.clone().qr() {
                        // a code shown here, or one scanned: a newer one
                        // (both sides showed, then one scanned) replaces it
                        self.emit(Self::request_json(&req, "qr", json!({})));
                        let mut st = self.state.lock().await;
                        let task = self.rt.spawn(self.watch_qr(flow.clone(), qr.clone()));
                        if let Some((_, old)) = st.qr.insert(flow.clone(), (qr, task)) {
                            old.abort();
                        }
                    } else {
                        self.emit(Self::request_json(&req, "unsupported", json!({})));
                    }
                    false
                }
                VerificationRequestState::Done => {
                    self.emit(Self::request_json(&req, "done", json!({})));
                    true
                }
                VerificationRequestState::Cancelled(info) => {
                    self.emit(Self::request_json(
                        &req,
                        "cancelled",
                        json!({"reason": info.reason(), "by_us": info.cancelled_by_us()}),
                    ));
                    true
                }
            };
            if done {
                break;
            }
            current = changes.next().await;
        }
        let mut st = self.state.lock().await;
        st.requests.remove(&flow);
        st.sas.remove(&flow);
        if let Some((_, task)) = st.qr.remove(&flow) {
            task.abort();
        }
    }

    /// A QR verification's steps ("qr_verification"): "shown" with the code
    /// to draw (width, modules), "scanned" when the other device read it
    /// (the user confirms it says so), "reciprocated" when we read theirs
    /// and wait for them, then "done" or "cancelled".
    pub(crate) async fn watch_qr(&'static self, flow: String, qr: QrVerification) {
        let mut changes = qr.changes();
        let mut current = Some(qr.state());
        while let Some(state) = current.take() {
            tracing::info!(%flow, we_started = qr.we_started(), state = qr_state_name(&state), "qr verification");
            let mut ev = json!({"ev": "qr_verification", "flow_id": flow, "state": qr_state_name(&state)});
            let end = match &state {
                QrVerificationState::Started => {
                    match qr.to_qr_code() {
                        Ok(code) => {
                            if let (Value::Object(o), Value::Object(m)) = (&mut ev, super::qrlink::code_modules(&code)) {
                                o.extend(m);
                            }
                            ev["state"] = json!("shown");
                        }
                        Err(e) => {
                            self.error("verification_show_qr", &anyhow!("{e}"));
                            current = changes.next().await;
                            continue;
                        }
                    }
                    false
                }
                QrVerificationState::Cancelled(info) => {
                    ev["reason"] = json!(info.reason());
                    true
                }
                QrVerificationState::Done { .. } => true,
                _ => false,
            };
            self.emit(ev);
            if end {
                break;
            }
            current = changes.next().await;
        }
    }

    pub(crate) async fn watch_sas(&'static self, flow: String, sas: SasVerification) {
        let mut changes = sas.changes();
        let mut current = Some(sas.state());
        while let Some(state) = current.take() {
            // every step with who started it: a comparison that stalls is
            // read from these (dodoradio's on Beeper stopped without a trace)
            tracing::info!(%flow, we_started = sas.we_started(), state = sas_state_name(&state), "sas");
            match state {
                SasState::KeysExchanged { emojis: state_emojis, decimals: state_decimals } => {
                    // the state carries them; the accessor is only a fallback
                    let list = state_emojis.map(|e| e.emojis).or_else(|| sas.emoji());
                    let emojis: Vec<Value> = list
                        .map(|e| e.iter().map(|e| json!({"symbol": e.symbol, "description": e.description})).collect())
                        .unwrap_or_default();
                    let (a, b, c) = state_decimals;
                    let decimals = Some(vec![a, b, c]);
                    tracing::info!(%flow, emojis = emojis.len(), "sas keys exchanged");
                    self.emit(json!({"ev": "sas", "flow_id": flow, "state": "keys_exchanged",
                                     "emojis": emojis, "decimals": decimals}));
                }
                // the other side started the comparison (Element's "Start" after
                // the request was accepted here, or its start crossing ours):
                // agree to it, or both wait. Only the emojis that follow
                // decide; nothing is trusted yet
                ref s if accepts_their_start(s, sas.we_started()) => {
                    tracing::info!(%flow, "sas started by the other side, accepting");
                    if let Err(e) = sas.accept().await {
                        self.error("verification_accept", &anyhow!("{e}"));
                    }
                }
                SasState::Confirmed => {
                    self.emit(json!({"ev": "sas", "flow_id": flow, "state": "confirmed"}));
                }
                SasState::Done { .. } => {
                    self.emit(json!({"ev": "sas", "flow_id": flow, "state": "done"}));
                    break;
                }
                SasState::Cancelled(info) => {
                    self.emit(json!({"ev": "sas", "flow_id": flow, "state": "cancelled",
                                     "reason": info.reason()}));
                    break;
                }
                _ => {}
            }
            current = changes.next().await;
        }
    }

    pub(crate) async fn request(&self, flow: &str) -> Result<VerificationRequest> {
        self.state.lock().await.requests.get(flow).cloned().context("no such verification")
    }

    pub(crate) async fn sas(&self, flow: &str) -> Result<SasVerification> {
        self.state.lock().await.sas.get(flow).cloned().context("no emoji verification in progress")
    }

    /// Verifying this device with another of the own ones; the flow then
    /// goes on as "verification" events.
    pub(crate) async fn verification_request_self(&'static self) -> Result<()> {
        let client = self.client().await?;
        let own = client.user_id().context("no user id")?.to_owned();
        let identity = client
            .encryption()
            .get_user_identity(&own)
            .await?
            .context("own identity not known yet; wait for the first sync")?;
        let req = identity.request_verification_with_methods(our_methods()).await?;
        self.spawn_login_task(self.watch_request(req)).await;
        Ok(())
    }

    /// Verifying someone else: a request in a direct chat with them (the
    /// SDK finds or makes it), the same emoji flow as for one's own devices.
    pub(crate) async fn verify_user(&'static self, user_id: &str) -> Result<()> {
        let client = self.client().await?;
        let user = UserId::parse(user_id.trim())?;
        let identity = client
            .encryption()
            .get_user_identity(&user)
            .await?
            .context("they have not set up verification (no cross-signing keys)")?;
        let req = identity.request_verification_with_methods(our_methods()).await?;
        self.spawn_login_task(self.watch_request(req)).await;
        Ok(())
    }

    /// One of another person's devices, verified with that device alone
    /// (a request to it, not to the person's direct chat): the flow then
    /// goes as for a person. Whether its end also verifies the person is
    /// the SDK's (the identity the device sends in its MAC; not tried on a
    /// phone yet). The SDK signs only our own
    /// devices by hand (Device::verify), so it is always the comparison.
    pub(crate) async fn verify_device(&'static self, user_id: &str, device_id: &str) -> Result<()> {
        let client = self.client().await?;
        let user = UserId::parse(user_id.trim())?;
        if client.user_id() == Some(&*user) {
            bail!("own devices are verified from the own device list");
        }
        let id: OwnedDeviceId = device_id.trim().into();
        let device = client.encryption().get_device(&user, &id).await?.context("no such device of theirs is known")?;
        let req = device.request_verification_with_methods(our_methods()).await?;
        self.spawn_login_task(self.watch_request(req)).await;
        Ok(())
    }

    pub(crate) async fn verification_accept(&self, flow: &str) -> Result<()> {
        self.request(flow).await?.accept_with_methods(our_methods()).await?;
        Ok(())
    }

    pub(crate) async fn verification_start_sas(&self, flow: &str) -> Result<()> {
        self.request(flow).await?.start_sas().await?;
        Ok(())
    }

    pub(crate) async fn verification_confirm(&self, flow: &str) -> Result<()> {
        self.sas(flow).await?.confirm().await?;
        Ok(())
    }

    pub(crate) async fn verification_mismatch(&self, flow: &str) -> Result<()> {
        self.sas(flow).await?.mismatch().await?;
        Ok(())
    }

    /// This device's code for the other one to scan: "qr_verification"
    /// "shown" follows (watch_qr).
    pub(crate) async fn verification_show_qr(&self, flow: &str) -> Result<()> {
        self.request(flow).await?.generate_qr_code().await?.context("no code can be made for this verification")?;
        Ok(())
    }

    /// The other device's code as the camera read it; the reciprocation
    /// goes out at once and "qr_verification" "reciprocated" follows. A code
    /// that is not this verification's is an error, and the camera looks on.
    pub(crate) async fn verification_scan_qr(&self, flow: &str, data: &str) -> Result<()> {
        let code = code_for_flow(flow, data)?;
        let scanned = self.request(flow).await?.scan_qr_code(code).await;
        let scanned = scanned.map_err(|e| match scan_refusal(&e) {
            Some(marker) => anyhow!(marker),
            None => anyhow::Error::from(e),
        })?;
        scanned.context("this verification cannot take a code now")?;
        Ok(())
    }

    /// The other device read this device's code and says so: trusted.
    pub(crate) async fn verification_qr_confirm(&self, flow: &str) -> Result<()> {
        let qr = self.state.lock().await.qr.get(flow).map(|(qr, _)| qr.clone()).context("no QR verification in progress")?;
        qr.confirm().await?;
        Ok(())
    }

    pub(crate) async fn verification_cancel(&self, flow: &str) -> Result<()> {
        self.request(flow).await?.cancel().await?;
        Ok(())
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    /// A code with the wrong keys gets the marker the camera page shows
    /// its own text for; another scan error keeps the SDK's text.
    /// Planted-bug: return None for KeyMismatch in scan_refusal.
    #[test]
    fn wrong_keys_are_told_apart() {
        use matrix_sdk_base::crypto::ScanError;
        let wrong = matrix_sdk::Error::from(ScanError::KeyMismatch { expected: "a".into(), found: "b".into() });
        assert_eq!(scan_refusal(&wrong), Some(KEYS_MISMATCH));
        let other = matrix_sdk::Error::from(ScanError::MissingCrossSigningIdentity(
            matrix_sdk::ruma::owned_user_id!("@a:localhost")));
        assert_eq!(scan_refusal(&other), None);
    }

    /// A verification code (the SDK's own example) drawn as Rustrx draws
    /// it, read back by the scanner's decoder, and sent on padded as Qt's
    /// toBase64 pads it: the same code comes out, with its flow.
    /// Planted-bug: drop the trim of '=' in verification_code (a padded
    /// scan is refused), or the QrCodeScanV1 check in qr_ways.
    #[test]
    fn a_verification_code_reads_back() {
        // one byte more than the SDK's example: 103 bytes, so base64 pads
        let bytes: &[u8] = b"MATRIX\x02\x00\x00\x0f$test:localhost\
kS /\x92i\x1e6\xcd'g\xf9#\x11\xd8\x8a\xa2\xf61\x05\x1b6\xef\xfc\xa4%\x80\x1a\x0c\xd2\xe8\x04\
\xbdR|\xf8n\x07\xa4\x1f\xb4\xcc3\x0eBT\xe7[~\xfd\x87\xd06B\xdfoVv%\x9b\x86\xae\xbcM\
SHARED_SECRET!";
        let data = QrVerificationData::from_bytes(bytes).unwrap();
        let code = qrcode::QrCode::new(data.to_bytes().unwrap()).unwrap();
        let drawn = super::super::qrlink::code_modules(&code);
        let n = drawn["width"].as_u64().unwrap() as usize;
        let modules = drawn["modules"].as_str().unwrap().as_bytes();
        let (cell, quiet) = (4, 16);
        let side = n * cell + 2 * quiet;
        let mut pixels = vec![255u8; side * side];
        for y in quiet..side - quiet {
            for x in quiet..side - quiet {
                if modules[(y - quiet) / cell * n + (x - quiet) / cell] == b'1' {
                    pixels[y * side + x] = 0;
                }
            }
        }
        let read = crate::decode_qr(&pixels, side, side, side).expect("the drawn code reads");
        let mut b64 = matrix_sdk_base::crypto::vodozemac::base64_encode(&read);
        while b64.len() % 4 != 0 {
            b64.push('=');
        }
        assert!(b64.ends_with('='), "the test must send a padded code");
        let back = verification_code(&b64).unwrap();
        assert_eq!(back, data);
        assert_eq!(back.flow_id(), "$test:localhost");
        // a login code or a link is no verification code
        assert!(verification_code("aHR0cHM6Ly9leGFtcGxlLm9yZw==").is_err());
        // another verification's code is refused before the SDK sees it
        // (planted-bug: drop the flow check in code_for_flow)
        assert!(code_for_flow("$test:localhost", &b64).is_ok());
        assert!(code_for_flow("$other:localhost", &b64).is_err());
        assert!(code_for_flow("$test:localhost", "aHR0cHM6Ly9leGFtcGxlLm9yZw==").is_err());

        use VerificationMethod::*;
        assert_eq!(qr_ways(&[SasV1, QrCodeShowV1, QrCodeScanV1, ReciprocateV1]), (true, true));
        assert_eq!(qr_ways(&[SasV1, QrCodeShowV1, ReciprocateV1]), (false, true));
        assert_eq!(qr_ways(&[SasV1, QrCodeScanV1, ReciprocateV1]), (true, false));
        assert_eq!(qr_ways(&[SasV1, QrCodeShowV1, QrCodeScanV1]), (false, false));
        assert!(our_methods().contains(&QrCodeScanV1));
    }

    /// The other side's start is agreed to whoever sent the request: the
    /// Beeper case is a request from here (the SDK's we_started() is true
    /// for the comparison too) whose start the other device's replaced.
    /// Our own start (Created) and later states are left alone.
    /// Planted-bug: accept only `if !we_started` (0.7 to 0.8.7: the
    /// crossed start was never accepted and both sides waited).
    #[test]
    fn their_start_is_accepted_whoever_requested() {
        use matrix_sdk::ruma::events::key::verification::start::SasV1ContentInit;
        let protocols = || SasV1ContentInit {
            key_agreement_protocols: vec![],
            hashes: vec![],
            message_authentication_codes: vec![],
            short_authentication_string: vec![],
        }
        .into();
        for we_started in [true, false] {
            assert!(accepts_their_start(&SasState::Started { protocols: protocols() }, we_started), "{we_started}");
            assert!(!accepts_their_start(&SasState::Created { protocols: protocols() }, we_started));
            assert!(!accepts_their_start(&SasState::Confirmed, we_started));
        }
    }

    fn raw(v: Value) -> Raw<OriginalSyncRoomMessageEvent> {
        Raw::new(&v).unwrap().cast_unchecked()
    }

    /// Only an in-room request is picked out, from its raw fields; plain
    /// messages, other types and a redacted request are left alone.
    /// Planted-bug: drop the msgtype check (every message is looked up as
    /// a request).
    #[test]
    fn only_verification_requests_are_picked_out() {
        let request = json!({"type": "m.room.message", "event_id": "$req", "sender": "@a:x", "origin_server_ts": 1,
                             "content": {"msgtype": "m.key.verification.request", "body": "", "to": "@b:x",
                                         "from_device": "D", "methods": ["m.sas.v1"]}});
        assert_eq!(verification_request_of(&raw(request.clone())), Some((OwnedUserId::try_from("@a:x").unwrap(), "$req".into())));
        let mut text = request.clone();
        text["content"] = json!({"msgtype": "m.text", "body": "hi"});
        assert_eq!(verification_request_of(&raw(text)), None);
        let mut other = request.clone();
        other["type"] = json!("m.sticker");
        assert_eq!(verification_request_of(&raw(other)), None);
        let mut redacted = request;
        redacted["content"] = json!({});
        redacted["unsigned"] = json!({"redacted_because": {"type": "m.room.redaction"}});
        assert_eq!(verification_request_of(&raw(redacted)), None);
    }
}
