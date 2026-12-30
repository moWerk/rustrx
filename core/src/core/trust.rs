// SPDX-License-Identifier: GPL-3.0-or-later
//! Trust in other people: a warning in the open room when someone's
//! identity (cross-signing master key) changes, what the room's members'
//! devices are like, and a person's devices for their page.
//! (part of `impl Core`; verifying itself is verification.rs)

use super::*;
use matrix_sdk_base::crypto::{IdentityState, IdentityStatusChange};
use std::collections::BTreeMap;

/// A warning's kind as the UI reads it; none for a state that needs none.
pub(crate) fn warning_name(state: &IdentityState) -> Option<&'static str> {
    match state {
        // their identity changed since it was first seen here
        IdentityState::PinViolation => Some("pin_violation"),
        // it changed after we had verified it: the serious one
        IdentityState::VerificationViolation => Some("verification_violation"),
        IdentityState::Pinned | IdentityState::Verified => None,
    }
}

/// The room's warnings after one batch of the SDK's stream: a person in a
/// violation is added (or changes kind), anyone else is taken out. The
/// stream only names who changed, so the whole set is kept here.
pub(crate) fn apply_changes(warnings: &mut BTreeMap<OwnedUserId, &'static str>, changes: &[IdentityStatusChange]) {
    for change in changes {
        match warning_name(&change.changed_to) {
            Some(kind) => {
                warnings.insert(change.user_id.clone(), kind);
            }
            None => {
                warnings.remove(&change.user_id);
            }
        }
    }
}

/// How a member's devices stand, for the room's state: "unsigned" when
/// one of them is not verified by its own owner (the red mark on messages,
/// someone could be listening in), "verified" when we verified the person
/// and so trust all their signed devices, else "signed" (the person
/// vouches for each device, we have not checked the person).
pub(crate) fn member_trust(person_verified: bool, devices_signed: &[bool]) -> &'static str {
    if devices_signed.iter().any(|s| !s) {
        "unsigned"
    } else if person_verified {
        "verified"
    } else {
        "signed"
    }
}

/// The room's state from its members' (`member_trust`): "unsigned" when
/// anyone has a device their owner did not verify, "verified" when every
/// other member is verified, "" otherwise (nothing to say).
pub(crate) fn room_trust_of(members: &[&str]) -> &'static str {
    if members.iter().any(|m| *m == "unsigned") {
        "unsigned"
    } else if !members.is_empty() && members.iter().all(|m| *m == "verified") {
        "verified"
    } else {
        ""
    }
}

/// Removes the room's warnings when its watch ends (aborted with the
/// room's page, or the stream gone).
struct WarningsGone<'a> {
    core: &'a Core,
    room_id: OwnedRoomId,
}

impl Drop for WarningsGone<'_> {
    fn drop(&mut self) {
        if let Ok(mut all) = self.core.identity_warnings.lock() {
            all.remove(&self.room_id);
        }
    }
}

impl Core {
    /// The open room's identity warnings, while its page is open: every
    /// change goes out as the full list ("identity_warnings", empty when
    /// all are gone). Never ends on its own: it is one arm of the room's
    /// task, and a room without encryption or a failed subscription must
    /// not end the timeline.
    pub(crate) async fn watch_identities(&self, room: Room) {
        let room_id = room.room_id().to_owned();
        if !room.encryption_state().is_encrypted() {
            return std::future::pending().await;
        }
        let mut stream = match room.subscribe_to_identity_status_changes().await {
            Ok(s) => Box::pin(s),
            Err(e) => {
                tracing::info!("identity warnings: not watched: {e}");
                return std::future::pending().await;
            }
        };
        let _gone = WarningsGone { core: self, room_id: room_id.clone() };
        // nobody in a violation yields nothing at first: an empty list, so a
        // page kept from an earlier open of the room shows no old warning
        self.emit(json!({"ev": "identity_warnings", "room_id": room_id.as_str(), "warnings": []}));
        while let Some(changes) = stream.next().await {
            // applied to the shared set, which the person's page reads and
            // identity_pin and identity_withdraw clear at once
            let warnings = match self.identity_warnings.lock() {
                Ok(mut all) => {
                    let set = all.entry(room_id.clone()).or_default();
                    apply_changes(set, &changes);
                    set.clone()
                }
                Err(_) => continue,
            };
            let mut list = Vec::new();
            for (user, kind) in &warnings {
                list.push(json!({"user_id": user.as_str(), "name": member_name(&room, user).await, "state": kind}));
            }
            tracing::info!(warnings = list.len(), "identity warnings");
            self.emit(json!({"ev": "identity_warnings", "room_id": room_id.as_str(), "warnings": list}));
        }
        std::future::pending().await
    }

    /// The warning about this person in a room whose page is open, if any.
    pub(crate) fn identity_warning(&self, room_id: &RoomId, user: &UserId) -> Option<&'static str> {
        self.identity_warnings.lock().ok()?.get(room_id)?.get(user).copied()
    }

    /// The person's warning gone from every open room's set, and each such
    /// room's list sent again: the page and the banner show it at once,
    /// without waiting for the SDK's stream.
    async fn forget_warning(&self, client: &Client, user: &UserId) {
        let changed: Vec<(OwnedRoomId, BTreeMap<OwnedUserId, &'static str>)> = match self.identity_warnings.lock() {
            Ok(mut all) => all
                .iter_mut()
                .filter_map(|(room, set)| set.remove(user).map(|_| (room.clone(), set.clone())))
                .collect(),
            Err(_) => return,
        };
        for (room_id, set) in changed {
            let Some(room) = client.get_room(&room_id) else { continue };
            let mut list = Vec::new();
            for (u, kind) in &set {
                list.push(json!({"user_id": u.as_str(), "name": member_name(&room, u).await, "state": kind}));
            }
            self.emit(json!({"ev": "identity_warnings", "room_id": room_id.as_str(), "warnings": list}));
        }
    }

    /// Restricted mode (MSC4153: a client SHOULD prevent sending to someone
    /// whose identity changed without acknowledging the change): the people
    /// in this encrypted room whose identity changed since it was first
    /// seen here, not accepted yet (pin_violation); empty when relaxed, or
    /// in a room without encryption. The open room's set is the one its
    /// banner shows; another room (a notification's reply, a forward) asks
    /// the SDK once, whose first answer is the room's current state.
    /// A verified person's change is the key strategy's own refusal.
    pub(crate) async fn identity_hold(&self, room_id: &str) -> Result<Vec<String>> {
        if !crate::restricted() {
            return Ok(Vec::new());
        }
        let room = self.room(room_id).await?;
        if !room.encryption_state().is_encrypted() {
            return Ok(Vec::new());
        }
        let open = self.identity_warnings.lock().ok().and_then(|all| all.get(room.room_id()).cloned());
        let users = match open {
            Some(set) => set.into_iter().filter(|(_, kind)| *kind == "pin_violation").map(|(u, _)| u.to_string()).collect(),
            None => {
                let mut stream = Box::pin(room.subscribe_to_identity_status_changes().await?);
                // the first item, ready at once, is the room's state; none
                // when nobody is in a violation
                match stream.next().now_or_never() {
                    Some(Some(changes)) => changes
                        .iter()
                        .filter(|c| warning_name(&c.changed_to) == Some("pin_violation"))
                        .map(|c| c.user_id.to_string())
                        .collect(),
                    _ => Vec::new(),
                }
            }
        };
        Ok(users)
    }

    /// The hold before a message goes into a room (commands.rs): refused,
    /// with "send_held" naming who, until each change is accepted on their
    /// page (identity_pin).
    pub(crate) async fn refuse_held_send(&self, room_id: &str) -> Result<()> {
        let users = self.identity_hold(room_id).await?;
        if users.is_empty() {
            return Ok(());
        }
        tracing::info!(people = users.len(), "restricted mode: send held for a changed identity");
        self.emit(json!({"ev": "send_held", "room_id": room_id, "users": users}));
        // a refusal the UI words itself ("send_held"), as the composer's notice
        Err(super::checks::Refusal {
            reason: "send_held",
            fields: json!({}),
            message: "not sent: someone's identity changed; accept it on their page first (restricted mode)".to_owned(),
        }
        .into())
    }

    /// The person's changed identity accepted as theirs ("pin_violation"
    /// gone); the room's warning goes through the SDK's stream.
    pub(crate) async fn identity_pin(&self, user_id: &str, room_id: Option<&str>) -> Result<()> {
        let client = self.client().await?;
        let user = UserId::parse(user_id.trim())?;
        let identity = client.encryption().get_user_identity(&user).await?.context("no identity known for them")?;
        identity.pin().await?;
        self.forget_warning(&client, &user).await;
        self.user_info(user_id, room_id).await
    }

    /// Our earlier verification of a person taken back, after their
    /// identity changed ("verification_violation" gone); they are then
    /// unverified, as anyone we never verified.
    pub(crate) async fn identity_withdraw(&self, user_id: &str, room_id: Option<&str>) -> Result<()> {
        let client = self.client().await?;
        let user = UserId::parse(user_id.trim())?;
        let identity = client.encryption().get_user_identity(&user).await?.context("no identity known for them")?;
        identity.withdraw_verification().await?;
        self.forget_warning(&client, &user).await;
        self.user_info(user_id, room_id).await
    }

    /// One of another person's devices blocked (the SDK's blacklist: it gets
    /// no room keys from us, whatever its trust) or let back ("unset", its
    /// trust from cross-signing again): "user_info" again.
    pub(crate) async fn set_device_blocked(&self, user_id: &str, device_id: &str, blocked: bool, room_id: Option<&str>) -> Result<()> {
        let client = self.client().await?;
        let user = UserId::parse(user_id.trim())?;
        if client.user_id() == Some(&*user) {
            bail!("own devices are removed from the own device list instead");
        }
        let id: OwnedDeviceId = device_id.trim().into();
        let device = client.encryption().get_device(&user, &id).await?.context("no such device of theirs is known")?;
        device.set_local_trust(device_trust(blocked)).await?;
        tracing::info!(blocked, "device trust set");
        self.user_info(user_id, room_id).await
    }

    /// Send anyway (#11, the author's decision 2026-12-26: a user who
    /// accepts it explicitly may send to unverified devices, as a phone
    /// without sailfish-secrets may keep its store with less protection):
    /// the devices the send was refused for get the local trust "ignored"
    /// (the share strategy then counts them as trusted; one's own devices
    /// too, which Block leaves out), and the room's messages held for
    /// unverified devices go again. A device blocked meanwhile stays
    /// blocked.
    /// Refused in restricted mode (MSC4153: no keys to devices their owner
    /// did not cross-sign), whoever sends the command.
    pub(crate) async fn send_anyway(&self, room_id: &str, devices: &[(String, String)]) -> Result<()> {
        use matrix_sdk::send_queue::LocalEchoContent;
        refuse_in_restricted_mode("send anyway")?;
        let client = self.client().await?;
        let room = self.room(room_id).await?;
        let mut ignored = 0;
        for (user_id, device_id) in devices {
            let user = UserId::parse(user_id.trim())?;
            let id: OwnedDeviceId = device_id.trim().into();
            let Some(device) = client.encryption().get_device(&user, &id).await? else { continue };
            if device.is_blacklisted() {
                continue;
            }
            device.set_local_trust(send_anyway_trust()).await?;
            ignored += 1;
        }
        let echoes = client.send_queue().local_echoes().await?;
        let mut again = 0;
        for echo in echoes.get(room.room_id()).map(|l| l.as_slice()).unwrap_or(&[]) {
            if let LocalEchoContent::Event { send_handle, send_error: Some(error), .. } = &echo.content {
                if matches!(error, matrix_sdk::QueueWedgeError::InsecureDevices { .. }) {
                    send_handle.unwedge().await?;
                    again += 1;
                }
            }
        }
        room.send_queue().set_enabled(true);
        tracing::info!(devices = ignored, messages = again, "send anyway");
        Ok(())
    }

    /// The people of the direct chats we verified, now and whenever an
    /// identity changes ("verified_users", for the room list's badge).
    pub(crate) async fn verified_users_task(&'static self, client: Client) {
        let mut stream = match client.encryption().user_identities_stream().await {
            Ok(s) => Box::pin(s),
            Err(e) => {
                tracing::info!("verified users: not watched: {e}");
                return;
            }
        };
        loop {
            let mut users = std::collections::BTreeSet::new();
            for room in client.joined_rooms() {
                if !room.is_direct().await.unwrap_or(false) {
                    continue;
                }
                for target in room.direct_targets() {
                    let Some(u) = target.as_user_id() else { continue };
                    if client.encryption().get_user_identity(u).await.ok().flatten().is_some_and(|i| i.is_verified()) {
                        users.insert(u.to_string());
                    }
                }
            }
            self.emit(json!({"ev": "verified_users", "users": users.into_iter().collect::<Vec<_>>()}));
            if stream.next().await.is_none() {
                break;
            }
        }
    }

    /// The room's outgoing key dropped (nheko's /discardsession): the
    /// next message makes a new one and shares it with the members' devices
    /// as they are then. "room_key_discarded" once done.
    pub(crate) async fn discard_room_key(&self, room_id: &str) -> Result<()> {
        let room = self.room(room_id).await?;
        if !room.encryption_state().is_encrypted() {
            bail!("this room is not encrypted");
        }
        room.discard_room_key().await?;
        tracing::info!("room key discarded");
        self.emit(json!({"ev": "room_key_discarded", "room_id": room.room_id().as_str()}));
        Ok(())
    }

    /// A person's devices for their page, from the crypto store: each with
    /// its trust, "verified" (by us, through the person), "signed" (by its
    /// owner only) or "unsigned"; and the member's trust (`member_trust`).
    /// The names are the owner's own choice: the page shows the device ID
    /// beside each.
    pub(crate) async fn user_devices(&self, client: &Client, user: &UserId) -> (Vec<Value>, &'static str) {
        let verified = client.encryption().get_user_identity(user).await.ok().flatten().is_some_and(|i| i.is_verified());
        let Ok(devices) = client.encryption().get_user_devices(user).await else { return (Vec::new(), "") };
        let mut list = Vec::new();
        let mut signed = Vec::new();
        for d in devices.devices().filter(|d| !d.is_deleted()) {
            let trust = if d.is_verified() { "verified" } else if d.is_cross_signed_by_owner() { "signed" } else { "unsigned" };
            signed.push(d.is_cross_signed_by_owner());
            list.push(json!({"device_id": d.device_id().as_str(), "name": d.display_name(), "trust": trust,
                             "blocked": d.is_blacklisted()}));
        }
        // a stable order: by name, then ID
        list.sort_by(|a, b| {
            let key = |v: &Value| (v["name"].as_str().unwrap_or("").to_lowercase(), v["device_id"].as_str().unwrap_or("").to_owned());
            key(a).cmp(&key(b))
        });
        (list, member_trust(verified, &signed))
    }

    /// The room's state of its other members' devices ("room_trust"):
    /// state "unsigned", "verified" or "" (`room_trust_of`), and how many
    /// members have an unsigned device. Only for an encrypted room, and not
    /// for one with more members than ROOM_TRUST_MAX_MEMBERS (state "").
    pub(crate) async fn room_trust(&self, room_id: &str) -> Result<()> {
        let room = self.room(room_id).await?;
        let client = self.client().await?;
        let own = client.user_id().context("no user id")?.to_owned();
        let mut ev = json!({"ev": "room_trust", "room_id": room.room_id().as_str(), "state": "", "unsigned_members": 0});
        if room.encryption_state().is_encrypted() {
            let members = room.members(RoomMemberships::JOIN).await?;
            if members.len() <= ROOM_TRUST_MAX_MEMBERS {
                let mut each = Vec::new();
                for m in members.iter().filter(|m| m.user_id() != &*own) {
                    each.push(self.user_devices(&client, m.user_id()).await.1);
                }
                ev["state"] = json!(room_trust_of(&each));
                ev["unsigned_members"] = json!(each.iter().filter(|m| **m == "unsigned").count());
            }
        }
        self.emit(ev);
        Ok(())
    }
}

/// The refusal of what restricted mode does not allow (send anyway, an
/// Element group call in an encrypted room), in the core: the menus only
/// hide it, any caller of the command protocol meets this.
pub(crate) fn refuse_in_restricted_mode(what: &str) -> Result<()> {
    if crate::restricted() {
        bail!("{what}: not available in restricted mode");
    }
    Ok(())
}

/// A device's local trust for Block (BlackListed) and Unblock (Unset:
/// its trust comes from cross-signing again, never "Verified" by hand).
pub(crate) fn device_trust(blocked: bool) -> matrix_sdk_base::crypto::LocalTrust {
    use matrix_sdk_base::crypto::LocalTrust;
    if blocked { LocalTrust::BlackListed } else { LocalTrust::Unset }
}

/// The local trust Send anyway gives a device: Ignored (keys go to it,
/// the strategy no longer refuses it), never Verified (that is cross-
/// signing's) nor Unset (refused again at the next send).
pub(crate) fn send_anyway_trust() -> matrix_sdk_base::crypto::LocalTrust {
    matrix_sdk_base::crypto::LocalTrust::Ignored
}

#[cfg(test)]
mod tests {
    use super::*;

    /// Planted-bug: Send anyway as Unset (the next send is refused again)
    /// or Verified (a device verified by a tap).
    #[test]
    fn send_anyway_ignores() {
        assert_eq!(send_anyway_trust(), matrix_sdk_base::crypto::LocalTrust::Ignored);
    }

    /// Planted-bug: Unblock as LocalTrust::Verified (a device verified by
    /// a tap), or Block as Ignored (keys still go to it).
    #[test]
    fn block_and_unblock_trust() {
        use matrix_sdk_base::crypto::LocalTrust;
        assert_eq!(device_trust(true), LocalTrust::BlackListed);
        assert_eq!(device_trust(false), LocalTrust::Unset);
    }

    fn change(user: &str, to: IdentityState) -> IdentityStatusChange {
        IdentityStatusChange { user_id: OwnedUserId::try_from(user).unwrap(), changed_to: to }
    }

    /// The kept set follows the stream's deltas: a violation is added, a
    /// pinned or verified state takes the person out, a later batch that
    /// names someone else leaves the first in.
    /// Planted-bug: make `warning_name` return None for
    /// VerificationViolation (a verified person's reset shows no warning).
    #[test]
    fn warnings_follow_the_stream() {
        let mut w = BTreeMap::new();
        apply_changes(&mut w, &[change("@a:x", IdentityState::PinViolation), change("@b:x", IdentityState::VerificationViolation)]);
        assert_eq!(w.get(&OwnedUserId::try_from("@a:x").unwrap()), Some(&"pin_violation"));
        assert_eq!(w.get(&OwnedUserId::try_from("@b:x").unwrap()), Some(&"verification_violation"));
        apply_changes(&mut w, &[change("@a:x", IdentityState::Pinned)]);
        assert_eq!(w.len(), 1);
        assert!(w.contains_key(&OwnedUserId::try_from("@b:x").unwrap()));
        apply_changes(&mut w, &[change("@b:x", IdentityState::Verified)]);
        assert!(w.is_empty());
    }

    /// One device its owner did not verify makes the member, and the room,
    /// "unsigned"; a room is "verified" only when every other member is.
    /// Planted-bug: `any` for `all` in room_trust_of's verified branch.
    #[test]
    fn room_trust_from_members() {
        assert_eq!(member_trust(true, &[true, false]), "unsigned");
        assert_eq!(member_trust(false, &[true, true]), "signed");
        assert_eq!(member_trust(true, &[true]), "verified");
        assert_eq!(member_trust(true, &[]), "verified");
        assert_eq!(room_trust_of(&["verified", "signed"]), "");
        assert_eq!(room_trust_of(&["verified", "unsigned"]), "unsigned");
        assert_eq!(room_trust_of(&["verified", "verified"]), "verified");
        assert_eq!(room_trust_of(&[]), "");
    }
}
