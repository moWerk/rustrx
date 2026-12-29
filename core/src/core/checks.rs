// SPDX-License-Identifier: GPL-3.0-or-later
//! Refusals the UI words itself (0.8.4 audit): a plain http server, a
//! consent page on another host, a browser login as someone else or ended
//! by an error on the loopback (0.8.6, NET-10), cancelled on the account
//! service's page, a refused password (0.9.4); and when a session the
//! server ended counts as gone for good. Pure where it can be,
//! so the tests below hold the rules.

use std::net::IpAddr;

use serde_json::{json, Value};

/// An error the UI says in its own words: `reason` and `fields` go out with
/// the event (login_error, error, qr_grant), `message` is for the log.
#[derive(Debug)]
pub(crate) struct Refusal {
    pub(crate) reason: &'static str,
    pub(crate) fields: Value,
    pub(crate) message: String,
}

impl std::fmt::Display for Refusal {
    fn fmt(&self, f: &mut std::fmt::Formatter<'_>) -> std::fmt::Result {
        f.write_str(&self.message)
    }
}

impl std::error::Error for Refusal {}

/// `ev` with the refusal's reason and fields, when `err` is one.
pub(crate) fn with_refusal(mut ev: Value, err: &anyhow::Error) -> Value {
    if let Some(r) = err.downcast_ref::<Refusal>() {
        ev["reason"] = json!(r.reason);
        if let (Value::Object(o), Value::Object(f)) = (&mut ev, &r.fields) {
            o.extend(f.clone());
        }
    }
    ev
}

/// Whether a plain http address stays on this phone or the home network:
/// localhost and IP literals in 127/8, ::1, 10/8, 172.16/12, 192.168/16 and
/// fc00::/7. A name (server.lan) counts as remote: what it resolves to is
/// not checked here.
fn local_host(address: &url::Url) -> bool {
    match address.host() {
        Some(url::Host::Domain(d)) => d.eq_ignore_ascii_case("localhost"),
        Some(url::Host::Ipv4(ip)) => local_ip(IpAddr::V4(ip)),
        Some(url::Host::Ipv6(ip)) => local_ip(IpAddr::V6(ip)),
        None => false,
    }
}

fn local_ip(ip: IpAddr) -> bool {
    match ip {
        IpAddr::V4(v4) => v4.is_loopback() || v4.is_private(),
        IpAddr::V6(v6) => v6.is_loopback() || (v6.segments()[0] & 0xfe00) == 0xfc00,
    }
}

/// The host of a homeserver reached over plain http away from the phone
/// and the home network (audit NET-3), None when it is fine; in
/// restricted mode the home network is no exception (0.9.7).
pub(crate) fn insecure_http(homeserver: &url::Url) -> Option<String> {
    insecure_http_in(homeserver, crate::restricted())
}

pub(crate) fn insecure_http_in(homeserver: &url::Url, restricted: bool) -> Option<String> {
    if homeserver.scheme() != "http" || (!restricted && local_host(homeserver)) {
        return None;
    }
    Some(homeserver.host_str().unwrap_or("").to_owned())
}

/// The refusal for such a server: for every login, whether the address was
/// typed, came from .well-known or from a QR code. A saved session is not
/// asked (restore keeps working).
pub(crate) fn refuse_insecure(homeserver: &url::Url) -> anyhow::Result<()> {
    match insecure_http(homeserver) {
        None => Ok(()),
        Some(host) => Err(Refusal {
            reason: "insecure_http",
            fields: json!({"server": host}),
            message: format!("{host} answers only over plain http; refused"),
        }
        .into()),
    }
}

/// The refusal for a typed address, before the client is built: building it
/// goes to the network (discovery), and an address nothing answers kept a
/// refused login waiting past the test's minute (plain_http_servers_are_refused
/// on GitHub's runner). A server name without a scheme is asked over https;
/// where its .well-known points is checked after the build.
pub(crate) fn refuse_insecure_typed(server: &str) -> anyhow::Result<()> {
    match url::Url::parse(server.trim()) {
        Ok(u) if u.scheme() == "http" => refuse_insecure(&u),
        _ => Ok(()),
    }
}

/// Whether the consent page a new device sent is the account service's
/// own (audit NET-2): https, on the host of the service's issuer or of its
/// device authorization endpoint. None when it is; else the page's host.
pub(crate) fn foreign_consent_page(page: &url::Url, issuer: &url::Url, device_endpoint: Option<&url::Url>) -> Option<String> {
    let host = page.host_str().unwrap_or("").to_ascii_lowercase();
    let ours = |u: &url::Url| u.scheme() == "https" && u.host_str().is_some_and(|h| h.eq_ignore_ascii_case(&host));
    if page.scheme() == "https" && !host.is_empty() && (ours(issuer) || device_endpoint.is_some_and(ours)) {
        return None;
    }
    Some(host)
}

/// The account a browser login ended in against the one typed (audit
/// NET-7): only a full Matrix ID was typed is anything compared. None when
/// they agree (or nothing to compare); else the refusal.
pub(crate) fn other_account(typed: Option<&str>, got: &str) -> Option<Refusal> {
    let typed = typed.map(|u| u.trim()).filter(|u| u.starts_with('@') && u.contains(':'))?;
    if typed.eq_ignore_ascii_case(got) {
        return None;
    }
    Some(Refusal {
        reason: "other_account",
        fields: json!({"got": got, "wanted": typed}),
        message: format!("the browser logged in {got}, not {typed}; logged out again"),
    })
}

/// A browser login (OAuth) whose loopback answer was an error (audit
/// NET-10): any app on the phone can answer the loopback first, and the
/// error's text is the answerer's own, so the UI words it itself and the
/// text goes only to the log. The user's cancel is cancelled_in_browser;
/// other errors (a state no login waits for, a malformed answer) keep
/// their texts: None.
pub(crate) fn interrupted_login(err: &matrix_sdk::Error) -> Option<Refusal> {
    use matrix_sdk::authentication::oauth::{error::OAuthAuthorizationCodeError, OAuthError};
    let matrix_sdk::Error::OAuth(e) = err else { return None };
    matches!(&**e, OAuthError::AuthorizationCode(OAuthAuthorizationCodeError::Authorization(_))).then(|| Refusal {
        reason: "login_interrupted",
        fields: json!({}),
        message: "the browser login was interrupted".to_owned(),
    })
}

/// The user's own Cancel on the account service's page (OAuth
/// access_denied, which the SDK calls Cancelled; 0.9.4 C3): no error to
/// show, the login page stays as it was. Not "login cancelled", the
/// Cancel in Rustrx: that one does not bring Rustrx back to the front,
/// and here the browser is in front.
pub(crate) fn cancelled_in_browser(err: &matrix_sdk::Error) -> Option<Refusal> {
    use matrix_sdk::authentication::oauth::{error::OAuthAuthorizationCodeError, OAuthError};
    let matrix_sdk::Error::OAuth(e) = err else { return None };
    matches!(&**e, OAuthError::AuthorizationCode(OAuthAuthorizationCodeError::Cancelled)).then(|| Refusal {
        reason: "browser_cancelled",
        fields: json!({}),
        message: "the login was cancelled in the browser".to_owned(),
    })
}

/// A password login the server refused with M_FORBIDDEN (Synapse:
/// "Invalid username/password"): the UI says it in its own words (0.9.4
/// F5), the server's text goes only to the log. Other refusals (a
/// deactivated account, too many tries) keep their texts: None.
pub(crate) fn wrong_password(kind: Option<&matrix_sdk::ruma::api::error::ErrorKind>) -> Option<Refusal> {
    use matrix_sdk::ruma::api::error::ErrorKind;
    matches!(kind, Some(ErrorKind::Forbidden)).then(|| Refusal {
        reason: "wrong_password",
        fields: json!({}),
        message: "the server refused the user name or the password".to_owned(),
    })
}

/// How the server refused the token refresh that ended a session.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub(crate) enum Refused {
    /// the session has no refresh token: the request's own 401 is the answer
    NoRefreshToken,
    /// the homeserver's /refresh said M_UNKNOWN_TOKEN: it knows no such
    /// refresh token (Synapse: "refresh token does not exist")
    UnknownToken,
    /// any other refusal: M_FORBIDDEN (Synapse: rotated and the next one
    /// used, or expired), OAuth invalid_grant, anything else
    Other,
}

/// Whether a session the server ended is gone for good (a hard logout: the
/// store and media go, audit SEC6) or may come back with a login (kept, as
/// 3aab50e made it). No refusal of a token refresh ever counts: hard only
/// when every one of these holds:
/// - the session has no refresh token, so the request's own 401 is the
///   server's whole answer, and it said soft_logout false. A refused
///   refresh proves nothing: Synapse deletes a refresh token two rotations
///   back, so a session.json that missed two saved rotations is refused
///   with M_UNKNOWN_TOKEN ("refresh token does not exist") just as a
///   removed device is, and M_FORBIDDEN is a rotation already used;
/// - the session is a classic Matrix login on a server without an account
///   service (Synapse's own tokens): with one (MAS: matrix.org, tchncs.de)
///   an access token that merely ran out is answered "Token is not active"
///   with soft_logout false, the same as a session ended elsewhere (the
///   tchncs.de loss 3aab50e fixed), so nothing there tells the two apart.
/// A refresh that got no answer never reaches this (session_gone).
pub(crate) fn hard_logout(soft_logout: bool, account_service: Option<bool>, oauth_session: bool, refused: Refused) -> bool {
    !soft_logout && !oauth_session && account_service == Some(false) && refused == Refused::NoRefreshToken
}

/// A file a command was given, deleted after its upload only when the app
/// made it for that send: in its outgoing folder (audit FFI-9). A user's
/// own file, given by a later caller, stays.
pub(crate) fn made_for_sending(path: &std::path::Path) -> bool {
    path.is_absolute()
        && path.parent().and_then(|d| d.file_name()).is_some_and(|n| n == crate::consts::OUTGOING_DIR)
        && !path.components().any(|c| matches!(c, std::path::Component::ParentDir))
}

/// The removal after an upload, only for such a file.
pub(crate) async fn remove_if_made_for_sending(path: &std::path::Path) {
    if made_for_sending(path) {
        tokio::fs::remove_file(path).await.ok();
    } else {
        tracing::warn!("upload: a file outside the outgoing folder kept");
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn url(s: &str) -> url::Url {
        url::Url::parse(s).unwrap()
    }

    /// Plain http only on the phone and the home network.
    /// Planted-bug: `local_host` true for every Domain (server.lan passes).
    #[test]
    fn plain_http_only_at_home() {
        for ok in ["https://matrix.org/", "http://localhost:8008/", "http://127.0.0.1:8008/", "http://127.5.0.1/",
                   "http://[::1]:8008/", "http://10.1.2.3/", "http://172.16.0.1/", "http://172.31.255.255/",
                   "http://192.168.2.15:8008/", "http://[fd00::1]/", "http://[fc00::1]/"] {
            assert_eq!(insecure_http(&url(ok)), None, "{ok}");
        }
        for (bad, host) in [("http://matrix.example.org/", "matrix.example.org"), ("http://server.lan:8008/", "server.lan"),
                            ("http://172.32.0.1/", "172.32.0.1"), ("http://8.8.8.8/", "8.8.8.8"),
                            ("http://[2001:db8::1]/", "[2001:db8::1]"), ("http://192.169.0.1/", "192.169.0.1"),
                            ("http://localhost.example.org/", "localhost.example.org")] {
            assert_eq!(insecure_http(&url(bad)).as_deref(), Some(host), "{bad}");
        }
        let err = refuse_insecure(&url("http://matrix.example.org/")).unwrap_err();
        let ev = with_refusal(json!({"ev": "login_error", "message": "x"}), &err);
        assert_eq!(ev["reason"], "insecure_http");
        assert_eq!(ev["server"], "matrix.example.org");
        assert_eq!(ev["message"], "x");
        // through context, as the login paths add it
        let wrapped = Err::<(), _>(err).map_err(|e| e.context("login")).unwrap_err();
        assert_eq!(with_refusal(json!({}), &wrapped)["reason"], "insecure_http");
        // any other error adds nothing
        assert_eq!(with_refusal(json!({"cmd": "x"}), &anyhow::anyhow!("other")), json!({"cmd": "x"}));
    }

    /// Restricted mode takes away the home network's exception: plain
    /// http is refused everywhere; https always passes.
    /// Planted-bug: insecure_http_in ignores `restricted`.
    #[test]
    fn restricted_mode_refuses_plain_http_at_home_too() {
        for home in ["http://localhost:8008/", "http://192.168.2.15:8008/", "http://[fd00::1]/"] {
            assert_eq!(insecure_http_in(&url(home), false), None, "{home}");
            assert!(insecure_http_in(&url(home), true).is_some(), "{home}");
        }
        assert_eq!(insecure_http_in(&url("https://192.168.2.15/"), true), None);
    }

    /// A typed address is refused before anything is built or asked: a
    /// plain http one away from home; a bare server name or https passes
    /// on to discovery. Planted-bug: only "https" let through (bare names
    /// refused); planted-bug: the scheme compared case-sensitively on the
    /// raw text (HTTP:// passes).
    #[test]
    fn a_typed_plain_http_address_is_refused_first() {
        for bad in ["http://203.0.113.1:9", "HTTP://matrix.example.org", " http://matrix.example.org/ "] {
            let err = refuse_insecure_typed(bad).unwrap_err();
            assert_eq!(with_refusal(json!({}), &err)["reason"], "insecure_http", "{bad}");
        }
        for ok in ["matrix.org", "https://matrix.org", "http://192.168.2.15:8008", "http://localhost:8008", "example.org:8448", ""] {
            assert!(refuse_insecure_typed(ok).is_ok(), "{ok}");
        }
    }

    /// A loopback answer with an error (NET-10): a fixed reason and text,
    /// none of the answerer's words in the event; the user's own cancel
    /// keeps its text. Planted-bug: the refusal's message carrying `{e}`, or
    /// AccessDenied mapped too.
    #[test]
    fn an_error_from_the_loopback_is_worded_by_the_ui() {
        use matrix_sdk::authentication::oauth::error::{
            AuthorizationCodeErrorResponseType as Kind, OAuthAuthorizationCodeError, StandardErrorResponse,
        };
        use matrix_sdk::authentication::oauth::OAuthError;
        let planted = "Your account is locked, call +1 555 0100";
        let answer = StandardErrorResponse::new(Kind::InvalidRequest, Some(planted.to_owned()), None);
        let err = matrix_sdk::Error::from(OAuthError::from(OAuthAuthorizationCodeError::from(answer)));
        let e = anyhow::Error::new(interrupted_login(&err).expect("an Authorization error is worded by the UI"));
        // as the login paths emit it
        let ev = with_refusal(json!({"ev": "login_error", "message": format!("{e:#}")}), &e);
        assert_eq!(ev["reason"], "login_interrupted");
        assert!(!ev.to_string().contains("locked"), "{ev}");
        assert!(err.to_string().contains("locked"), "the log keeps the raw text: {err}");
        // the user's Cancel in the browser (access_denied) and the rest
        let denied = StandardErrorResponse::new(Kind::AccessDenied, Some(planted.to_owned()), None);
        let cancel = matrix_sdk::Error::from(OAuthError::from(OAuthAuthorizationCodeError::from(denied)));
        assert!(interrupted_login(&cancel).is_none());
        let state = matrix_sdk::Error::from(OAuthError::from(OAuthAuthorizationCodeError::InvalidState));
        assert!(interrupted_login(&state).is_none());
    }

    /// The Cancel on the account service's own page (0.9.4 C3): a reason
    /// the UI shows nothing for, and not the exact "login cancelled" (the
    /// Cancel in Rustrx, which keeps Rustrx where it is: this one must
    /// bring it back from the browser). Planted-bugs: the message made
    /// "login cancelled", or every Authorization error taken as a cancel.
    #[test]
    fn a_cancel_in_the_browser_is_no_error() {
        use matrix_sdk::authentication::oauth::error::{
            AuthorizationCodeErrorResponseType as Kind, OAuthAuthorizationCodeError, StandardErrorResponse,
        };
        use matrix_sdk::authentication::oauth::OAuthError;
        let denied = StandardErrorResponse::new(Kind::AccessDenied, None, None);
        let cancel = matrix_sdk::Error::from(OAuthError::from(OAuthAuthorizationCodeError::from(denied)));
        let e = anyhow::Error::new(cancelled_in_browser(&cancel).expect("access_denied is the user's cancel"));
        let ev = with_refusal(json!({"ev": "login_error", "message": format!("{e:#}")}), &e);
        assert_eq!(ev["reason"], "browser_cancelled");
        assert!(!ev["message"].as_str().unwrap().starts_with("login cancelled"), "{ev}");
        let other = StandardErrorResponse::new(Kind::InvalidRequest, None, None);
        let other = matrix_sdk::Error::from(OAuthError::from(OAuthAuthorizationCodeError::from(other)));
        assert!(cancelled_in_browser(&other).is_none());
        let state = matrix_sdk::Error::from(OAuthError::from(OAuthAuthorizationCodeError::InvalidState));
        assert!(cancelled_in_browser(&state).is_none());
    }

    /// A refused password (0.9.4 F5): M_FORBIDDEN only, worded by the UI.
    /// Planted-bugs: every refusal taken as a wrong password (a deactivated
    /// account, a rate limit), or the server's text in the event.
    #[test]
    fn a_refused_password_is_worded_by_the_ui() {
        use matrix_sdk::ruma::api::error::ErrorKind;
        let e = anyhow::Error::new(wrong_password(Some(&ErrorKind::Forbidden)).expect("M_FORBIDDEN is a wrong password"));
        let ev = with_refusal(json!({"ev": "login_error", "message": format!("{e:#}")}), &e);
        assert_eq!(ev["reason"], "wrong_password");
        assert!(!ev.to_string().contains("Invalid username"), "{ev}");
        assert!(wrong_password(Some(&ErrorKind::UserDeactivated)).is_none());
        assert!(wrong_password(Some(&ErrorKind::Unknown)).is_none());
        assert!(wrong_password(None).is_none());
    }

    /// The consent page only on the account service's host, over https.
    /// Planted-bug: compare the scheme only (any https host passes).
    #[test]
    fn consent_page_only_on_the_account_service() {
        let issuer = url("https://account.matrix.org/");
        let device = url("https://account.matrix.org/oauth2/device");
        assert_eq!(foreign_consent_page(&url("https://account.matrix.org/link?code=AB"), &issuer, Some(&device)), None);
        assert_eq!(foreign_consent_page(&url("https://ACCOUNT.matrix.org/link"), &issuer, None), None);
        // the device endpoint's host alone is enough
        let other_issuer = url("https://matrix.example.org/");
        assert_eq!(foreign_consent_page(&url("https://auth.example.org/link"), &other_issuer, Some(&url("https://auth.example.org/oauth2/device"))), None);
        assert_eq!(foreign_consent_page(&url("https://account.matrix.org.evil.example/link"), &issuer, Some(&device)).as_deref(),
                   Some("account.matrix.org.evil.example"));
        assert_eq!(foreign_consent_page(&url("http://account.matrix.org/link"), &issuer, Some(&device)).as_deref(),
                   Some("account.matrix.org"));
        assert_eq!(foreign_consent_page(&url("https://example.invalid/device"), &issuer, Some(&device)).as_deref(),
                   Some("example.invalid"));
        // an http issuer (an http homeserver's) makes no page ours
        assert!(foreign_consent_page(&url("http://10.0.0.2/link"), &url("http://10.0.0.2/"), None).is_some());
    }

    /// A browser login as someone else than typed is refused; nothing to
    /// compare without a full Matrix ID.
    /// Planted-bug: compare the localparts only.
    #[test]
    fn browser_login_must_be_the_typed_account() {
        assert!(other_account(Some("@anna:example.org"), "@anna:example.org").is_none());
        assert!(other_account(Some(" @Anna:Example.org "), "@anna:example.org").is_none());
        assert!(other_account(None, "@eve:example.org").is_none());
        assert!(other_account(Some(""), "@eve:example.org").is_none());
        assert!(other_account(Some("anna"), "@eve:example.org").is_none());
        let r = other_account(Some("@anna:example.org"), "@eve:example.org").unwrap();
        assert_eq!(r.reason, "other_account");
        assert_eq!(r.fields, json!({"got": "@eve:example.org", "wanted": "@anna:example.org"}));
        assert!(other_account(Some("@anna:example.org"), "@anna:evil.example").is_some());
    }

    /// Only the app's own copies for a send are deleted after the upload.
    /// Planted-bug: no check (a user's picture given to set_own_avatar
    /// would go).
    #[test]
    fn only_files_made_for_sending_are_deleted() {
        use std::path::Path;
        let out = "/home/u/.cache/app/outgoing";
        assert!(made_for_sending(Path::new(&format!("{out}/avatar-1.jpg"))));
        assert!(made_for_sending(Path::new(&format!("{out}/1700000000000-thumb.jpg"))));
        assert!(!made_for_sending(Path::new("/home/u/Pictures/me.jpg")));
        assert!(!made_for_sending(Path::new("/home/u/Pictures/outgoing")));
        assert!(!made_for_sending(Path::new(&format!("{out}/../../../Pictures/me.jpg"))));
        assert!(!made_for_sending(Path::new(&format!("{out}/sub/x.jpg"))));
        assert!(!made_for_sending(Path::new("outgoing/x.jpg")));
        assert!(!made_for_sending(Path::new("")));
    }

    /// Which ended sessions wipe. Planted-bug: `hard = !soft_logout`
    /// (the tchncs.de case, an account service, would wipe again).
    #[test]
    fn only_a_session_gone_for_good_wipes() {
        use Refused::*;
        // classic Synapse without refresh tokens: the device removed elsewhere
        assert!(hard_logout(false, Some(false), false, NoRefreshToken));
        // the server's own hint that a login brings it back
        assert!(!hard_logout(true, Some(false), false, NoRefreshToken));
        // a refused refresh never counts: "does not exist" is also a
        // session.json two rotations behind, M_FORBIDDEN a rotation used
        assert!(!hard_logout(false, Some(false), false, UnknownToken));
        assert!(!hard_logout(true, Some(false), false, UnknownToken));
        assert!(!hard_logout(false, Some(false), false, Other));
        // an account service (MAS): an expiry and a removal look the same
        assert!(!hard_logout(false, Some(true), false, UnknownToken));
        assert!(!hard_logout(false, Some(true), false, NoRefreshToken));
        assert!(!hard_logout(false, Some(true), true, Other));
        // not known whether there is one (no answer to the question)
        assert!(!hard_logout(false, None, false, UnknownToken));
        // an OAuth session on a server said to have none
        assert!(!hard_logout(false, Some(false), true, UnknownToken));
    }
}
