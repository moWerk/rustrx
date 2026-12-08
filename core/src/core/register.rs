// SPDX-License-Identifier: GPL-3.0-or-later
//! A new account and a forgotten password, on servers that do both
//! through the Matrix API (the classic /register with its interactive auth,
//! and the password reset by the server's mail). Servers with an account
//! service (MAS: matrix.org and others) do both on their own pages: the
//! sign-up is login_oauth with `signup`, the reset its `recover` page.
//! (part of `impl Core`)
//!
//! The account is made with `inhibit_login`, on a client without a store;
//! the login that follows is the ordinary password login (login_password),
//! so the new account starts like any other: its device, its store, its
//! refresh token. Nothing of a registration is kept on disk; its password
//! lives in memory until the account is made or the registration ends.

use super::*;
use matrix_sdk::ruma::api::client::account::{change_password, register, request_password_change_token_via_email};
use matrix_sdk::ruma::api::error::ErrorKind;
use matrix_sdk::ruma::api::client::uiaa::{
    AuthFlow, AuthType, Dummy, EmailIdentity, FallbackAcknowledgement, RegistrationToken, Terms, ThirdpartyIdCredentials, UiaaInfo,
};
use matrix_sdk::ruma::{ClientSecret, OwnedClientSecret, OwnedSessionId};

/// A registration between its steps.
pub(crate) struct PendingRegistration {
    client: Client,
    homeserver: String,
    username: String,
    password: zeroize::Zeroizing<String>,
    /// the interactive auth's session and the flow chosen from its flows
    session: Option<String>,
    flow: Vec<AuthType>,
    /// the step the user was asked for last
    stage: Option<AuthType>,
}

/// A password reset waiting for the mail's link to be opened.
pub(crate) struct PendingReset {
    client: Client,
    secret: OwnedClientSecret,
    sid: OwnedSessionId,
}

/// The stages Rustrx can do: a dummy (nothing), a registration token
/// (asked for), the server's terms (shown with their links, accepted), and
/// a captcha on the server's own page in the browser (the stage's fallback
/// page). Email and phone numbers are not taken (G2 dropped, 12-07).
const DOABLE: &[AuthType] = &[AuthType::Dummy, AuthType::RegistrationToken, AuthType::Terms, AuthType::ReCaptcha];

/// The flow to go through: of those made only of stages Rustrx can do, the
/// one with the fewest stages in the browser, then the fewest stages.
pub(crate) fn choose_flow(flows: &[AuthFlow]) -> Option<Vec<AuthType>> {
    flows
        .iter()
        .filter(|f| f.stages.iter().all(|s| DOABLE.contains(s)))
        .min_by_key(|f| (f.stages.iter().filter(|s| **s == AuthType::ReCaptcha).count(), f.stages.len()))
        .map(|f| f.stages.clone())
}

/// The first stage of the flow not done yet.
pub(crate) fn next_stage(flow: &[AuthType], completed: &[AuthType]) -> Option<AuthType> {
    flow.iter().find(|s| !completed.contains(s)).cloned()
}

/// The terms a server asks to accept, from the stage's parameters: each
/// policy's name and link, English where there is one, else the first
/// language given.
pub(crate) fn terms_policies(params: &Value) -> Vec<Value> {
    let mut out = Vec::new();
    let policies = params.get("m.login.terms").and_then(|t| t.get("policies")).and_then(Value::as_object);
    for (key, policy) in policies.into_iter().flatten() {
        let Some(langs) = policy.as_object() else { continue };
        let entry = langs
            .get("en")
            .or_else(|| langs.iter().find(|(k, v)| *k != "version" && v.is_object()).map(|(_, v)| v));
        let Some(entry) = entry else { continue };
        let url = entry.get("url").and_then(Value::as_str).unwrap_or("");
        // a link the browser opens: https only
        if !url.starts_with("https://") {
            continue;
        }
        let name = entry.get("name").and_then(Value::as_str).unwrap_or(key);
        out.push(json!({"name": name, "url": url}));
    }
    out
}

/// The server's own page for a stage of an interactive-auth session (its
/// fallback); built here, never taken from the server.
pub(crate) fn stage_page(homeserver: &url::Url, stage: &str, session: &str) -> String {
    let mut u = homeserver.clone();
    let path = format!("{}/_matrix/client/v3/auth/{stage}/fallback/web", u.path().trim_end_matches('/'));
    u.set_path(&path);
    u.set_fragment(None);
    u.query_pairs_mut().clear().append_pair("session", session);
    u.to_string()
}

/// A user name as the server takes it: without a leading "@" and without
/// the server; lower case (Matrix IDs are).
pub(crate) fn username_of(typed: &str) -> Option<String> {
    let t = typed.trim().trim_start_matches('@');
    let t = t.split(':').next().unwrap_or("").to_lowercase();
    (!t.is_empty()).then_some(t)
}

impl Core {
    /// Asks the server for a new account: made at once on a server that
    /// asks for nothing, else "register_step" for the first step.
    pub(crate) async fn register_start(&'static self, homeserver: String, username: String, password: String) -> Result<()> {
        self.register_cancel().await;
        if self.state.lock().await.client.is_some() {
            bail!("already logged in");
        }
        let username = username_of(&username).context("enter a user name")?;
        if password.is_empty() {
            bail!("enter a password");
        }
        let server = Self::server_of(None, &Some(homeserver))?;
        super::checks::refuse_insecure_typed(&server)?;
        let client = self.build_client(&server, false).await.map_err(|e| anyhow!("{server}: {e}"))?;
        super::checks::refuse_insecure(&client.homeserver())?;
        let pending = PendingRegistration {
            client,
            homeserver: server,
            username,
            password: zeroize::Zeroizing::new(password),
            session: None,
            flow: Vec::new(),
            stage: None,
        };
        self.register_send(pending, None).await
    }

    /// The step asked for, done: a token, the terms accepted, or the
    /// browser's page finished.
    pub(crate) async fn register_continue(&'static self, token: Option<String>, accept: bool) -> Result<()> {
        let Some(pending) = self.registration.lock().await.take() else {
            bail!("no registration is under way");
        };
        let session = pending.session.clone();
        let auth = match pending.stage.clone() {
            Some(AuthType::RegistrationToken) => {
                let Some(token) = given(&token) else {
                    *self.registration.lock().await = Some(pending);
                    bail!("enter the registration token");
                };
                let mut t = RegistrationToken::new(token.to_owned());
                t.session = session;
                AuthData::RegistrationToken(t)
            }
            Some(AuthType::Terms) => {
                if !accept {
                    *self.registration.lock().await = Some(pending);
                    bail!("the server's terms have to be accepted");
                }
                let mut t = Terms::new();
                t.session = session;
                AuthData::Terms(t)
            }
            Some(_) => AuthData::FallbackAcknowledgement(FallbackAcknowledgement::new(session.context("the server gave no session")?)),
            None => bail!("no step is waiting"),
        };
        self.register_send(pending, Some(auth)).await
    }

    pub(crate) async fn register_cancel(&self) {
        self.registration.lock().await.take();
    }

    /// One request to /register; its answer is the account (then the
    /// login), the next step, or the reason it cannot be made.
    async fn register_send(&'static self, mut pending: PendingRegistration, mut auth: Option<AuthData>) -> Result<()> {
        // a dummy stage is done at once, as often as the flow has one
        for _ in 0..8 {
            let mut request = register::v3::Request::new();
            request.username = Some(pending.username.clone());
            request.password = Some(pending.password.to_string());
            request.inhibit_login = true;
            request.auth = auth.take();
            match pending.client.send(request).await {
                Ok(made) => {
                    tracing::info!("register: account made, logging in");
                    let user = made.user_id.to_string();
                    let (password, homeserver) = (pending.password.to_string(), pending.homeserver.clone());
                    drop(pending);
                    return self.login_password(user, password, Some(homeserver)).await;
                }
                Err(e) => {
                    if let Some(info) = e.as_uiaa_response() {
                        match self.register_step(&mut pending, info) {
                            Some(next) => auth = Some(next),
                            None => {
                                *self.registration.lock().await = Some(pending);
                                return Ok(());
                            }
                        }
                        continue;
                    }
                    let kind = e.client_api_error_kind().cloned();
                    tracing::info!(?kind, "register: refused");
                    let step = match kind {
                        // no sign-ups from apps (or none at all)
                        Some(ErrorKind::Forbidden { .. }) | Some(ErrorKind::Unrecognized) => json!({"ev": "register_step", "step": "closed"}),
                        Some(ErrorKind::UserInUse) => json!({"ev": "register_step", "step": "error", "reason": "taken"}),
                        Some(ErrorKind::InvalidUsername) => json!({"ev": "register_step", "step": "error", "reason": "username"}),
                        Some(ErrorKind::WeakPassword) => json!({"ev": "register_step", "step": "error", "reason": "password"}),
                        _ => json!({"ev": "register_step", "step": "error", "message": format!("{e}")}),
                    };
                    self.emit(step);
                    return Ok(());
                }
            }
        }
        bail!("the server kept asking for steps")
    }

    /// The server's interactive auth answered: the stage to send at once
    /// (a dummy), or None after asking the user ("register_step").
    fn register_step(&self, pending: &mut PendingRegistration, info: &UiaaInfo) -> Option<AuthData> {
        if pending.session.is_none() || info.session.is_some() {
            pending.session = info.session.clone();
        }
        if pending.flow.is_empty() {
            match choose_flow(&info.flows) {
                Some(flow) => pending.flow = flow,
                None => {
                    let needs: Vec<&str> = info.flows.first().map(|f| f.stages.iter().map(|s| s.as_str()).collect()).unwrap_or_default();
                    self.emit(json!({"ev": "register_step", "step": "unsupported", "stages": needs}));
                    pending.stage = None;
                    return None;
                }
            }
        }
        // the same stage again: the last answer was refused (a wrong token)
        let refused = info.auth_error.as_ref().map(|e| e.message.clone());
        let stage = next_stage(&pending.flow, &info.completed)?;
        pending.stage = Some(stage.clone());
        let session = pending.session.clone().unwrap_or_default();
        let mut step = match stage {
            AuthType::Dummy => {
                let mut d = Dummy::new();
                d.session = pending.session.clone();
                return Some(AuthData::Dummy(d));
            }
            AuthType::RegistrationToken => json!({"ev": "register_step", "step": "token"}),
            AuthType::Terms => {
                let params = info
                    .params
                    .as_ref()
                    .and_then(|p| serde_json::from_str::<Value>(p.get()).ok())
                    .unwrap_or(Value::Null);
                json!({"ev": "register_step", "step": "terms", "policies": terms_policies(&params)})
            }
            other => json!({"ev": "register_step", "step": "browser", "url": stage_page(&pending.client.homeserver(), other.as_str(), &session)}),
        };
        if let Some(m) = refused {
            step["message"] = json!(m);
        }
        self.emit(step);
        None
    }

    /// A forgotten password. A server with an account service: its own
    /// recovery page ("password_reset" step "page" with the url, or
    /// "no_page"). Else the server's mail: without `email` the step "email"
    /// asks for it, with it the mail goes out ("mail_sent").
    pub(crate) async fn password_reset_start(&'static self, user: Option<String>, homeserver: Option<String>, email: Option<String>) -> Result<()> {
        self.reset.lock().await.take();
        let server = Self::server_of(user.as_deref(), &homeserver)?;
        super::checks::refuse_insecure_typed(&server)?;
        let client = self.build_client(&server, false).await.map_err(|e| anyhow!("{server}: {e}"))?;
        super::checks::refuse_insecure(&client.homeserver())?;
        if let Ok(meta) = client.oauth().server_metadata().await {
            let page = meta.issuer.join("recover")?;
            // the issuer comes from the server: only an https page is
            // fetched and opened
            if page.scheme() != "https" {
                self.emit(json!({"ev": "password_reset", "step": "no_page"}));
                return Ok(());
            }
            // MAS has the page (it says itself when recovery is off); another
            // account service may not
            let found = reqwest::Client::builder()
                .timeout(std::time::Duration::from_secs(10))
                .build()?
                .get(page.clone())
                .send()
                .await
                .map(|r| r.status() != reqwest::StatusCode::NOT_FOUND)
                .unwrap_or(true);
            tracing::info!(found, "password reset: the account service's page");
            if found {
                self.emit(json!({"ev": "password_reset", "step": "page", "url": page.to_string()}));
            } else {
                self.emit(json!({"ev": "password_reset", "step": "no_page"}));
            }
            return Ok(());
        }
        let Some(email) = given(&email) else {
            self.emit(json!({"ev": "password_reset", "step": "email"}));
            return Ok(());
        };
        let secret = ClientSecret::new();
        let request = request_password_change_token_via_email::v3::Request::new(secret.clone(), email.to_owned(), UInt::from(1u8));
        match client.send(request).await {
            Ok(r) => {
                tracing::info!("password reset: mail sent");
                *self.reset.lock().await = Some(PendingReset { client, secret, sid: r.sid });
                self.emit(json!({"ev": "password_reset", "step": "mail_sent"}));
            }
            Err(e) => {
                let reason = match e.client_api_error_kind() {
                    Some(ErrorKind::ThreepidNotFound) => json!("unknown_email"),
                    Some(ErrorKind::Unrecognized) | Some(ErrorKind::Forbidden { .. }) => json!("closed"),
                    _ => Value::Null,
                };
                tracing::info!(%reason, "password reset: refused");
                self.emit(json!({"ev": "password_reset", "step": "error", "reason": reason, "message": format!("{e}")}));
            }
        }
        Ok(())
    }

    /// The new password, after the mail's link was opened: "password_reset"
    /// with step "done", or "not_confirmed" while the link was not opened.
    pub(crate) async fn password_reset(&'static self, password: String, logout_devices: bool) -> Result<()> {
        let password = zeroize::Zeroizing::new(password);
        if password.is_empty() {
            bail!("enter the new password");
        }
        let Some(pending) = self.reset.lock().await.take() else {
            bail!("no password reset is under way");
        };
        let creds = ThirdpartyIdCredentials::new(pending.sid.clone(), pending.secret.clone());
        let request = |session: Option<String>| -> Result<change_password::v3::Request> {
            let mut request = change_password::v3::Request::new(password.to_string());
            request.logout_devices = logout_devices;
            // no constructor in ruma (non_exhaustive): made from its JSON
            let auth: EmailIdentity = serde_json::from_value(json!({
                "type": "m.login.email.identity", "threepid_creds": creds, "session": session,
            }))?;
            request.auth = Some(AuthData::EmailIdentity(auth));
            Ok(request)
        };
        // the server may first hand out its session for the step
        let mut answer = pending.client.send(request(None)?).await;
        if let Err(e) = &answer {
            if let Some(session) = e.as_uiaa_response().and_then(|i| i.session.clone()) {
                answer = pending.client.send(request(Some(session))?).await;
            }
        }
        match answer {
            Ok(_) => {
                tracing::info!(logout_devices, "password reset: done");
                self.emit(json!({"ev": "password_reset", "step": "done"}));
            }
            Err(e) if e.as_uiaa_response().is_some() => {
                // the link was not opened yet: kept, to try again
                *self.reset.lock().await = Some(pending);
                self.emit(json!({"ev": "password_reset", "step": "not_confirmed"}));
            }
            Err(e) => {
                self.emit(json!({"ev": "password_reset", "step": "error", "message": format!("{e}")}));
            }
        }
        Ok(())
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn flow(stages: &[AuthType]) -> AuthFlow {
        AuthFlow::new(stages.to_vec())
    }

    /// Planted-bugs: take the first flow as it comes (the email flow, which
    /// Rustrx cannot do, is first here); prefer the longer flow; count the
    /// captcha as no browser step.
    #[test]
    fn the_flow_rustrx_can_do() {
        let email = flow(&[AuthType::EmailIdentity]);
        let captcha = flow(&[AuthType::ReCaptcha, AuthType::Terms]);
        let token = flow(&[AuthType::RegistrationToken, AuthType::Terms]);
        let dummy = flow(&[AuthType::Dummy]);
        assert_eq!(choose_flow(&[email.clone(), captcha.clone(), token.clone()]), Some(vec![AuthType::RegistrationToken, AuthType::Terms]));
        assert_eq!(choose_flow(&[email.clone(), captcha.clone()]), Some(vec![AuthType::ReCaptcha, AuthType::Terms]));
        assert_eq!(choose_flow(&[token, dummy]), Some(vec![AuthType::Dummy]));
        assert_eq!(choose_flow(&[email]), None);
        assert_eq!(choose_flow(&[]), None);
    }

    /// Planted-bug: return the first stage of the flow whatever was done
    /// (the token is asked for again and again).
    #[test]
    fn the_next_stage_skips_the_done_ones() {
        let flow = [AuthType::RegistrationToken, AuthType::Terms];
        assert_eq!(next_stage(&flow, &[]), Some(AuthType::RegistrationToken));
        assert_eq!(next_stage(&flow, &[AuthType::RegistrationToken]), Some(AuthType::Terms));
        assert_eq!(next_stage(&flow, &[AuthType::RegistrationToken, AuthType::Terms]), None);
    }

    /// The terms as Synapse sends them: English first, another language
    /// otherwise, a link that is not https left out.
    /// Planted-bugs: take "version" as a language; keep http links.
    #[test]
    fn terms_from_the_stage_parameters() {
        let params = json!({"m.login.terms": {"policies": {
            "privacy_policy": {"version": "1.0", "en": {"name": "Privacy Policy", "url": "https://example.org/privacy"}},
            "tos": {"version": "2", "de": {"name": "Nutzungsbedingungen", "url": "https://example.org/tos-de"}},
            "bad": {"version": "1", "en": {"name": "Bad", "url": "http://example.org/x"}}
        }}});
        let got = terms_policies(&params);
        assert_eq!(got.len(), 2, "{got:?}");
        assert!(got.contains(&json!({"name": "Privacy Policy", "url": "https://example.org/privacy"})));
        assert!(got.contains(&json!({"name": "Nutzungsbedingungen", "url": "https://example.org/tos-de"})));
        assert!(terms_policies(&Value::Null).is_empty());
    }

    /// Planted-bug: keep the path of a homeserver behind a prefix out (the
    /// page would be looked for at the host's root).
    #[test]
    fn the_stage_page() {
        let hs = url::Url::parse("https://example.org/matrix/").unwrap();
        assert_eq!(
            stage_page(&hs, "m.login.recaptcha", "abc def"),
            "https://example.org/matrix/_matrix/client/v3/auth/m.login.recaptcha/fallback/web?session=abc+def"
        );
    }

    /// Planted-bug: keep the server part ("@me:example.org" is sent whole).
    #[test]
    fn user_names_as_the_server_takes_them() {
        assert_eq!(username_of(" @Me:example.org "), Some("me".to_owned()));
        assert_eq!(username_of("alice"), Some("alice".to_owned()));
        assert_eq!(username_of("@"), None);
        assert_eq!(username_of("  "), None);
    }
}
