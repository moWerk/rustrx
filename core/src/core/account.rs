// SPDX-License-Identifier: GPL-3.0-or-later
//! The account: recovery and the encryption identity, room keys, devices,
//! the profile, ignored users and the media kept on the phone.
//! (part of `impl Core`; verification is in verification.rs)

use super::*;

impl Core {
    pub(crate) async fn recovery_recover(&self, key: &str) -> Result<()> {
        let client = self.client().await?;
        client.encryption().recovery().recover(key.trim()).await?;
        self.emit(json!({"ev": "recovery_done"}));
        Ok(())
    }

    /// The backup on, with a recovery key, and a passphrase that opens it
    /// too where one is given (recovery_recover takes either).
    pub(crate) async fn recovery_enable(&self, passphrase: Option<&str>) -> Result<()> {
        let client = self.client().await?;
        let recovery = client.encryption().recovery();
        let enable = recovery.enable().wait_for_backups_to_upload();
        let key = match passphrase {
            Some(p) => enable.with_passphrase(p).await?,
            None => enable.await?,
        };
        self.emit(json!({"ev": "recovery_key", "recovery_key": key}));
        Ok(())
    }

    /// A new recovery key, and with `passphrase` a new passphrase beside it;
    /// the old key (and an old passphrase) stop working.
    pub(crate) async fn recovery_reset(&self, passphrase: Option<&str>) -> Result<()> {
        let client = self.client().await?;
        let recovery = client.encryption().recovery();
        let reset = recovery.reset_key();
        let key = match passphrase {
            Some(p) => reset.with_passphrase(p).await?,
            None => reset.await?,
        };
        self.emit(json!({"ev": "recovery_key", "recovery_key": key}));
        Ok(())
    }

    /// No other device and no recovery key: new cross-signing keys, a new
    /// backup and recovery key. An account service asks for approval in
    /// the browser ("identity_reset_approval").
    pub(crate) async fn identity_reset(&self) -> Result<()> {
        use matrix_sdk::encryption::CrossSigningResetAuthType;
        let client = self.client().await?;
        let recovery = client.encryption().recovery();
        if let Some(handle) = recovery.reset_identity().await? {
            match handle.auth_type() {
                CrossSigningResetAuthType::OAuth(info) => {
                    let url = info.approval_url.to_string();
                    tracing::info!("identity reset: waiting for the approval in the browser");
                    self.emit(json!({"ev": "identity_reset_approval", "url": url}));
                    self.emit(json!({"ev": "open_url", "url": url}));
                    // the SDK polls for two minutes, with the reset's session
                    let auth = info.as_auth_data();
                    handle.reset(auth).await?;
                }
                CrossSigningResetAuthType::Uiaa(_) => {
                    handle.cancel().await;
                    bail!("this server asks for the password to reset the encryption, which Rustrx cannot do yet");
                }
            }
        }
        tracing::info!("identity reset: done, setting up the backup");
        let key = recovery.enable().wait_for_backups_to_upload().await?;
        self.emit(json!({"ev": "recovery_key", "recovery_key": key}));
        Ok(())
    }

    /// The keys to `path`'s folder (Documents), under its name or, when a
    /// file has it (an export earlier that day), `-2`, `-3`, ... before
    /// the extension. The SDK writes with File::create, which follows a
    /// link and truncates (audit FFI-4: a link planted in Documents led it
    /// into the crypto store): it writes into the private data folder, and
    /// the copy goes out new only and never through a link
    /// (export_new_file).
    pub(crate) async fn export_keys(&self, path: String, passphrase: &str) -> Result<()> {
        let client = self.client().await?;
        let path = PathBuf::from(path);
        let dir = path.parent().context("no folder to export to")?.to_owned();
        let name = path.file_name().and_then(|n| n.to_str()).context("no file name to export to")?;
        let private = super::media_cache::temp_path(&self.data_dir.join("keys-export.txt"));
        let written = async {
            client.encryption().export_room_keys(private.clone(), passphrase, |_| true).await?;
            let bytes = zeroize::Zeroizing::new(tokio::fs::read(&private).await?);
            let names = numbered_names(name, KEY_EXPORT_NAMES);
            let names: Vec<&str> = names.iter().map(String::as_str).collect();
            super::timeline::export_new_file(&dir, &names, &bytes)
        }
        .await;
        tokio::fs::remove_file(&private).await.ok();
        let out = written?;
        self.emit(json!({"ev": "keys_exported", "path": out.to_string_lossy()}));
        Ok(())
    }

    /// "Export keys and log out" (the Account tab's Danger Zone, 0.9.3
    /// F3): the room keys as export_keys writes them and a note beside
    /// them, both in `folder`; then the logout of "Log out now", which ends
    /// the session on the server and deletes the account's data here. The
    /// note is what another app needs besides the password: the Matrix ID,
    /// the homeserver and how to import the keys. No token is exported: the
    /// logout ends the session it belongs to. Nothing is removed unless
    /// the keys file reads back as written and opens with the passphrase
    /// (export_readable); any failure before that leaves the account as it
    /// was.
    pub(crate) async fn export_and_wipe(&'static self, folder: String, day: &str, passphrase: &str) -> Result<()> {
        let client = self.client().await?;
        let user = client.user_id().context("not logged in")?.to_string();
        let device = client.device_id().map(|d| d.to_string()).unwrap_or_default();
        let homeserver = client.homeserver().to_string();
        let dir = PathBuf::from(folder);
        let day = export_day(day);
        let private = super::media_cache::temp_path(&self.data_dir.join("keys-export.txt"));
        let written = async {
            client.encryption().export_room_keys(private.clone(), passphrase, |_| true).await?;
            let bytes = zeroize::Zeroizing::new(tokio::fs::read(&private).await?);
            let names = numbered_names(&format!("rustrx-keys-{day}.txt"), KEY_EXPORT_NAMES);
            let names: Vec<&str> = names.iter().map(String::as_str).collect();
            let keys_path = super::timeline::export_new_file(&dir, &names, &bytes)?;
            let (check, pass) = (keys_path.clone(), zeroize::Zeroizing::new(passphrase.to_owned()));
            let count = tokio::task::spawn_blocking(move || export_readable(&check, &bytes, &pass)).await??;
            let keys_name = keys_path.file_name().and_then(|n| n.to_str()).unwrap_or_default().to_owned();
            let note = session_note(&user, &homeserver, &device, &keys_name, count, &day);
            let names = numbered_names(&format!("rustrx-session-{day}.txt"), KEY_EXPORT_NAMES);
            let names: Vec<&str> = names.iter().map(String::as_str).collect();
            let note_path = super::timeline::export_new_file_mode(&dir, &names, note.as_bytes(), 0o600)?;
            anyhow::Ok((keys_path, note_path, count))
        }
        .await;
        tokio::fs::remove_file(&private).await.ok();
        let (keys_path, note_path, count) = written?;
        tracing::info!(keys = count, "export and wipe: keys written and read back, logging out");
        self.emit(json!({"ev": "session_exported", "keys_path": keys_path.to_string_lossy(),
                         "note_path": note_path.to_string_lossy(), "keys": count}));
        self.log_out_here(true, Some("session_exported")).await
    }

    pub(crate) async fn import_keys(&self, path: String, passphrase: &str) -> Result<()> {
        let client = self.client().await?;
        let result = client.encryption().import_room_keys(PathBuf::from(path), passphrase).await?;
        self.emit(json!({"ev": "keys_imported", "imported": result.imported_count, "total": result.total_count}));
        Ok(())
    }

    /// The account's devices: "devices". A server whose logins an account
    /// service (OAuth 2.0, MAS) keeps takes no password to remove a device:
    /// its page for that device goes with each (`manage_url`), and its
    /// device list as `account_url` (0.8 audit: the password prompt was a
    /// dead end on matrix.org).
    pub(crate) async fn devices(&self) -> Result<()> {
        use matrix_sdk::ruma::api::client::discovery::get_authorization_server_metadata::v1::{
            AccountManagementActionData, DeviceDeleteData,
        };
        let client = self.client().await?;
        let own = client.device_id().map(|d| d.to_string());
        let user = client.user_id().context("not logged in")?.to_owned();
        // also for a password login on such a server (an older session
        // carried over): the homeserver then asks for no password either
        let meta = match client.oauth().cached_server_metadata().await {
            Ok(m) if m.account_management_uri.is_some() => Some(m),
            Ok(_) => None,
            Err(e) => {
                tracing::info!("devices: no account service ({e})");
                None
            }
        };
        let account_url = meta
            .as_ref()
            .and_then(|m| m.account_management_url_with_action(AccountManagementActionData::DevicesList))
            .map(|u| u.to_string());
        let mut devices: Vec<Value> = Vec::new();
        for d in client.devices().await?.devices.iter() {
            // verified: cross-signed by us; keys: it has encryption keys at
            // all (a device without them is no risk to the account's keys)
            let crypto = client.encryption().get_device(&user, &d.device_id).await.ok().flatten();
            let manage_url = meta
                .as_ref()
                .and_then(|m| m.account_management_url_with_action(AccountManagementActionData::DeviceDelete(DeviceDeleteData::new(&d.device_id))))
                .map(|u| u.to_string());
            devices.push(json!({
                "manage_url": manage_url,
                "device_id": d.device_id.as_str(),
                "name": d.display_name,
                "last_seen_ts": d.last_seen_ts.map(|t| u64::from(t.0)),
                "last_seen_ip": d.last_seen_ip,
                "current": Some(d.device_id.to_string()) == own,
                "keys": crypto.is_some(),
                "verified": crypto.map(|c| c.is_verified()).unwrap_or(false),
            }));
        }
        // without an account service, a server that takes no password at
        // its login (single sign-on only) confirms a removal in the browser
        let in_browser = if meta.is_none() {
            match client.matrix_auth().get_login_types().await {
                Ok(t) => confirms_in_browser(&t.flows),
                Err(e) => {
                    tracing::info!("devices: login types not known ({e})");
                    false
                }
            }
        } else {
            false
        };
        self.emit(json!({"ev": "devices", "devices": devices, "account_url": account_url, "remove_in_browser": in_browser}));
        Ok(())
    }

    /// Logs a device out. The server asks for the password, or (single
    /// sign-on without an account service) for its sign-in page in the
    /// browser: "device_confirm_page" with that page, then the same
    /// request again with its `session` once the user is back.
    pub(crate) async fn delete_device(&self, device_id: String, password: String, session: Option<String>) -> Result<()> {
        let client = self.client().await?;
        let id: OwnedDeviceId = device_id.into();
        let done = self.delete_device_ids(&client, &[id], password, session).await?;
        if let Some(gone) = done {
            self.emit(json!({"ev": "device_deleted", "device_id": gone}));
        }
        Ok(())
    }

    /// Every device of the account but this one logged out in one request,
    /// confirmed as one device's removal is: "device_deleted" with an empty
    /// `device_id` (the page's "device_confirm_page" too).
    pub(crate) async fn delete_other_devices(&self, password: String, session: Option<String>) -> Result<()> {
        let client = self.client().await?;
        let own = client.device_id().context("no device id")?.to_owned();
        let all: Vec<OwnedDeviceId> = client.devices().await?.devices.into_iter().map(|d| d.device_id).collect();
        let ids = other_devices(all, &own);
        if ids.is_empty() {
            bail!("there is no other device to remove");
        }
        tracing::info!(devices = ids.len(), "devices: removing every other device");
        if self.delete_device_ids(&client, &ids, password, session).await?.is_some() {
            self.emit(json!({"ev": "device_deleted", "device_id": ""}));
        }
        Ok(())
    }

    /// The removal of `ids` with the server's confirmation. Some(the event's
    /// device_id) when done, None when the sign-in page was asked for.
    async fn delete_device_ids(&self, client: &Client, ids: &[OwnedDeviceId], password: String, session: Option<String>) -> Result<Option<String>> {
        // one device names itself in the events; several are "" (all others)
        let named = if ids.len() == 1 { ids[0].to_string() } else { String::new() };
        if let Some(session) = session {
            // back from the page: a second refusal means it was not finished
            if let Err(e) = client.delete_devices(ids, Some(AuthData::fallback_acknowledgement(session))).await {
                if e.as_uiaa_response().is_some() {
                    bail!("the sign-in page was not finished; tap Remove again");
                }
                return Err(e.into());
            }
        } else if let Err(e) = client.delete_devices(ids, None).await {
            let info = e.as_uiaa_response().context(format!("{e}"))?;
            match removal_stage(&info.flows, !password.is_empty()) {
                RemovalStage::Password => {
                    let auth = password_auth(client, info, &password, "remove a device; remove it from another client or the server's own page")?;
                    client.delete_devices(ids, Some(auth)).await?;
                }
                RemovalStage::Browser => {
                    let session = info.session.clone().context("the server gave no session for its sign-in page")?;
                    let url = sso_fallback_url(&client.homeserver(), &session);
                    self.emit(json!({"ev": "device_confirm_page", "device_id": named, "url": url, "session": session}));
                    return Ok(None);
                }
                RemovalStage::None => {
                    bail!("this server asks for a step Rustrx cannot do to remove a device; remove it from another client or the server's own page")
                }
            }
        }
        Ok(Some(named))
    }

    /// One's own time zone in the profile (MSC4175), the phone's IANA name,
    /// or none to take it out: the stable field, and the unstable one other
    /// clients read meanwhile. A server without the stable field (no
    /// extended profiles) gets the unstable one alone. "profile" again.
    pub(crate) async fn set_time_zone(&self, tz: Option<&str>) -> Result<()> {
        use matrix_sdk::ruma::profile::{ProfileFieldName, ProfileFieldValue};
        let client = self.client().await?;
        let account = client.account();
        match tz {
            Some(tz) => {
                if !super::rooms::time_zone_ok(tz) {
                    bail!("not a time zone name: {tz}");
                }
                let stable = account.set_profile_field(ProfileFieldValue::TimeZone(tz.to_owned())).await;
                let unstable = account
                    .set_profile_field(ProfileFieldValue::new(super::rooms::TZ_UNSTABLE, json!(tz))?)
                    .await;
                if stable.is_err() && unstable.is_err() {
                    stable?;
                }
            }
            None => {
                let stable = account.delete_profile_field(ProfileFieldName::TimeZone).await;
                let unstable = account.delete_profile_field(super::rooms::TZ_UNSTABLE.into()).await;
                if stable.is_err() && unstable.is_err() {
                    stable?;
                }
            }
        }
        tracing::info!(shared = tz.is_some(), "profile: time zone set");
        self.profile().await
    }

    /// One's own Matrix ID as a matrix.to link, and its QR code to draw:
    /// "own_qr". A scan of it opens a chat with us in any Matrix app.
    pub(crate) async fn own_qr(&self) -> Result<()> {
        let client = self.client().await?;
        let user = client.user_id().context("not logged in")?;
        let link = user_link(user.as_str());
        let mut ev = json!({"ev": "own_qr", "link": link});
        if let (Value::Object(o), Value::Object(m)) = (&mut ev, super::qrlink::code_modules(&qrcode::QrCode::new(link.as_bytes())?)) {
            o.extend(m);
        }
        self.emit(ev);
        Ok(())
    }

    /// What the server offers for the account itself: "account_options".
    /// An account service (OAuth 2.0, MAS) keeps the password and the
    /// account on its own page (`manage_url`, and `deactivate_url` where it
    /// has that page); a classic server says in its capabilities whether
    /// it takes a new password here (`change_password`).
    pub(crate) async fn account_options(&self) -> Result<()> {
        use matrix_sdk::ruma::api::client::discovery::get_authorization_server_metadata::v1::{
            AccountManagementAction, AccountManagementActionData,
        };
        let client = self.client().await?;
        let meta = match client.oauth().cached_server_metadata().await {
            Ok(m) if m.account_management_uri.is_some() => Some(m),
            Ok(_) => None,
            Err(e) => {
                tracing::info!("account options: no account service ({e})");
                None
            }
        };
        let manage_url = meta
            .as_ref()
            .and_then(|m| m.account_management_url_with_action(AccountManagementActionData::Profile))
            .map(|u| u.to_string());
        let deactivate_url = meta
            .as_ref()
            .filter(|m| m.is_account_management_action_supported(&AccountManagementAction::AccountDeactivate))
            .and_then(|m| m.account_management_url_with_action(AccountManagementActionData::AccountDeactivate))
            .map(|u| u.to_string());
        let change_password = meta.is_none()
            && match client.homeserver_capabilities().can_change_password().await {
                Ok(can) => can,
                Err(e) => {
                    tracing::info!("account options: capabilities not read ({e})");
                    false
                }
            };
        self.emit(json!({"ev": "account_options", "manage_url": manage_url,
                         "deactivate_url": deactivate_url, "change_password": change_password}));
        Ok(())
    }

    /// A new password, confirmed with the current one. The request is the
    /// SDK's as it is: the server logs the account's other devices out
    /// (the spec's default), this one stays.
    pub(crate) async fn change_password(&self, password: &str, new_password: &str) -> Result<()> {
        let client = self.client().await?;
        if new_password.is_empty() {
            bail!("a new password is needed");
        }
        if let Err(e) = client.account().change_password(new_password, None).await {
            let info = e.as_uiaa_response().context(format!("{e}"))?;
            let auth = password_auth(&client, info, password, "change the password here; change it on the server's own page")?;
            client.account().change_password(new_password, Some(auth)).await.map_err(refused_password)?;
        }
        tracing::info!("account: password changed");
        self.emit(json!({"ev": "password_changed"}));
        Ok(())
    }

    /// Closes the account on the server for good (nothing erased beyond
    /// what the server does anyway: `erase` false), confirmed with the
    /// password; then this phone's side goes as with a logout, its store
    /// and media too (the server's own logout is not asked: it knows the
    /// session no more).
    pub(crate) async fn deactivate_account(&'static self, password: &str) -> Result<()> {
        let client = self.client().await?;
        if let Err(e) = client.account().deactivate(None, None, false).await {
            let info = e.as_uiaa_response().context(format!("{e}"))?;
            let auth = password_auth(&client, info, password, "close the account here; close it on the server's own page")?;
            client.account().deactivate(None, Some(auth), false).await.map_err(refused_password)?;
        }
        tracing::warn!("account: deactivated on the server, removing it from this phone");
        drop(client);
        self.log_out_here(false, Some("deactivated")).await
    }

    /// Gives one of the own devices a new name (other people see it in
    /// their lists of our devices); the list is sent again ("devices").
    pub(crate) async fn rename_device(&self, device_id: &str, name: &str) -> Result<()> {
        let client = self.client().await?;
        let name = device_name(name).context("a device needs a name")?;
        let id: OwnedDeviceId = device_id.into();
        client.rename_device(&id, name).await?;
        self.devices().await
    }

    /// The own name and picture: "profile".
    pub(crate) async fn profile(&self) -> Result<()> {
        let client = self.client().await?;
        let name = client.account().get_display_name().await?;
        // one's own picture, cached beside the rooms' as "_own.img"
        let file = self.data_dir.join(AVATAR_DIR).join(OWN_AVATAR_FILE);
        let format = MediaFormat::Thumbnail(MediaThumbnailSettings::new(OWN_AVATAR_PX.into(), OWN_AVATAR_PX.into()));
        let avatar = match client.account().get_avatar(format).await {
            // only a picture Rustrx draws is kept (audit UC2)
            Ok(Some(bytes)) if crate::core::timeline::picture_extension(&bytes).is_some() && std::fs::write(&file, &bytes).is_ok() =>
                Some(file.to_string_lossy().into_owned()),
            Ok(None) => {
                std::fs::remove_file(&file).ok();
                None
            }
            _ => file.exists().then(|| file.to_string_lossy().into_owned()),
        };
        let version = std::fs::metadata(&file)
            .and_then(|m| m.modified())
            .ok()
            .and_then(|t| t.duration_since(std::time::UNIX_EPOCH).ok())
            .map(|d| d.as_millis() as u64);
        // one's own time zone as the profile has it (MSC4175), for the switch
        let user = client.user_id().context("not logged in")?.to_owned();
        let time_zone = client.account().fetch_user_profile_of(&user).await.ok()
            .and_then(|p| super::rooms::time_zone_from(|k| p.get(k).cloned()));
        self.emit(json!({"ev": "profile", "display_name": name, "time_zone": time_zone,
                         "user_id": client.user_id().map(|u| u.to_string()),
                         "avatar_path": avatar, "avatar_v": version}));
        Ok(())
    }

    /// One's own picture from a file (prepared by the UI as for a room).
    pub(crate) async fn set_own_avatar(&self, path: &str) -> Result<()> {
        let client = self.client().await?;
        let data = tokio::fs::read(path).await?;
        let mime = mime_guess::from_path(path).first_or(mime::IMAGE_JPEG);
        client.account().upload_avatar(&mime, data).await?;
        super::checks::remove_if_made_for_sending(std::path::Path::new(path)).await;
        // the new picture to the settings page
        self.profile().await
    }

    pub(crate) async fn set_display_name(&self, name: &str) -> Result<()> {
        let client = self.client().await?;
        client.account().set_display_name(Some(name)).await?;
        Ok(())
    }

    pub(crate) async fn ignore_user(&self, user_id: &str) -> Result<()> {
        let client = self.client().await?;
        client.account().ignore_user(&UserId::parse(user_id.trim())?).await?;
        self.ignored_users().await
    }

    pub(crate) async fn unignore_user(&self, user_id: &str) -> Result<()> {
        let client = self.client().await?;
        client.account().unignore_user(&UserId::parse(user_id.trim())?).await?;
        self.ignored_users().await
    }

    /// The users this account ignores, with the name their profile gives
    /// where the server tells it: "ignored_users".
    pub(crate) async fn ignored_users(&self) -> Result<()> {
        let client = self.client().await?;
        let ids = client.subscribe_to_ignore_user_list_changes().get();
        let mut users = Vec::new();
        for id in ids {
            let name = match UserId::parse(&id) {
                Ok(user) => client.account().fetch_user_profile_of(&user).await.ok()
                    .and_then(|p| p.get("displayname").and_then(Value::as_str).map(str::to_owned)),
                Err(_) => None,
            };
            users.push(json!({"user_id": id, "name": name}));
        }
        self.emit(json!({"ev": "ignored_users", "users": users}));
        Ok(())
    }

    /// The account's invite rule on its server (MSC4380, the stable
    /// m.invite_permission_config): whether the server offers it (its
    /// versions name the feature), and whether it turns every invitation
    /// away. "invite_rules".
    pub(crate) async fn invite_rules(&self) -> Result<()> {
        let client = self.client().await?;
        let supported = match client.unstable_features().await {
            Ok(f) => invite_rules_offered(f.iter().map(|f| f.as_str())),
            Err(e) => {
                tracing::info!("invite rules: no versions ({e})");
                false
            }
        };
        let block = if supported {
            let raw = client.account().fetch_account_data(INVITE_RULES_TYPE.into()).await?;
            raw.map(|r| invite_rules_block(&raw_value(&r))).unwrap_or(false)
        } else {
            false
        };
        self.emit(json!({"ev": "invite_rules", "supported": supported, "block": block}));
        Ok(())
    }

    /// Every invitation turned away by the server ("block"), or the rule
    /// taken off again (an empty content: invitations as usual). Only
    /// where the server offers it; "invite_rules" after.
    pub(crate) async fn set_invite_rules(&self, block: bool) -> Result<()> {
        let client = self.client().await?;
        let offered = client.unstable_features().await.map(|f| invite_rules_offered(f.iter().map(|f| f.as_str())))?;
        if !offered {
            bail!("the server has no invite rules (MSC4380)");
        }
        let content = if block { json!({"default_action": "block"}) } else { json!({}) };
        let raw = matrix_sdk::ruma::serde::Raw::new(&content)?.cast_unchecked();
        client.account().set_account_data_raw(INVITE_RULES_TYPE.into(), raw).await?;
        tracing::info!(block, "invite rules set");
        self.invite_rules().await
    }

    /// The account's media preview setting (MSC4278) as the store holds
    /// it: "media_preview_config" (also sent by sync.rs's
    /// media_preview_task at each login and change). The UI keeps its own
    /// copy (the media autoload setting, invitations' pictures) in step.
    pub(crate) async fn media_preview_config(&self) -> Result<()> {
        let client = self.client().await?;
        let config = client.account().get_media_preview_config_event_content().await?;
        self.emit(media_preview_json(config.as_ref()));
        Ok(())
    }

    /// Writes the setting to the account data (the SDK writes the
    /// unstable type), only the parts given; "media_preview_config" after.
    pub(crate) async fn set_media_preview_config(&self, media_previews: Option<&str>, invite_avatars: Option<&str>) -> Result<()> {
        use matrix_sdk::ruma::events::media_preview_config::{InviteAvatars, MediaPreviews};
        let client = self.client().await?;
        let account = client.account();
        if let Some(p) = media_previews {
            let policy = match p {
                "on" => MediaPreviews::On,
                "private" => MediaPreviews::Private,
                "off" => MediaPreviews::Off,
                _ => bail!("media_previews: on, private or off"),
            };
            account.set_media_previews_display_policy(policy).await?;
        }
        if let Some(a) = invite_avatars {
            let policy = match a {
                "on" => InviteAvatars::On,
                "off" => InviteAvatars::Off,
                _ => bail!("invite_avatars: on or off"),
            };
            account.set_invite_avatars_display_policy(policy).await?;
        }
        tracing::info!(media_previews, invite_avatars, "media preview config set");
        self.media_preview_config().await
    }

    /// The decrypted copies this app keeps, and the SDK's media cache;
    /// answered with the new sizes ("storage").
    pub(crate) async fn clear_media(&self) -> Result<()> {
        let media = self.data_dir.join(MEDIA_DIR);
        std::fs::remove_dir_all(&media).ok();
        std::fs::create_dir_all(&media).ok();
        let client = self.client().await?;
        // clean() only applies the retention policy, and none is set: it
        // removed nothing. For this one clean an expiry of zero takes every
        // cached picture and file; what the send queue still has to upload
        // is stored outside the policy and stays. The policy is put back.
        let media = client.media();
        let kept = kept_retention_policy(media.media_retention_policy().await?);
        media.set_media_retention_policy(sweep_policy(kept)).await?;
        let cleaned = media.clean().await;
        let restored = media.set_media_retention_policy(kept).await;
        cleaned?;
        restored?;
        self.storage_info().await
    }
}

/// The "media_preview_config" event: each value as MSC4278 names it, an
/// unknown one "off" (the MSC's rule), null where the account has none.
pub(crate) fn media_preview_json(c: Option<&matrix_sdk::ruma::events::media_preview_config::MediaPreviewConfigEventContent>) -> Value {
    let previews = c.and_then(|c| c.media_previews.as_ref()).map(|p| match p.as_str() {
        "on" => "on",
        "private" => "private",
        _ => "off",
    });
    let avatars = c.and_then(|c| c.invite_avatars.as_ref()).map(|a| if a.as_str() == "on" { "on" } else { "off" });
    json!({"ev": "media_preview_config", "media_previews": previews, "invite_avatars": avatars})
}

/// Whether invitations' pictures are fetched: yes unless the account's
/// setting says otherwise (MSC4278: on by default, an unknown value off).
pub(crate) fn invite_avatars_shown(c: Option<&matrix_sdk::ruma::events::media_preview_config::MediaPreviewConfigEventContent>) -> bool {
    c.and_then(|c| c.invite_avatars.as_ref()).is_none_or(|a| a.as_str() == "on")
}

/// The policy for clearing the SDK's media cache: everything the policy
/// covers has expired, and no automatic clean starts meanwhile.
fn sweep_policy(kept: matrix_sdk::media::MediaRetentionPolicy) -> matrix_sdk::media::MediaRetentionPolicy {
    kept.with_last_access_expiry(Some(std::time::Duration::ZERO)).with_cleanup_frequency(None)
}

/// The policy to put back: a sweep's own, left when the app ended in the
/// middle of one, is the SDK's empty default again.
fn kept_retention_policy(p: matrix_sdk::media::MediaRetentionPolicy) -> matrix_sdk::media::MediaRetentionPolicy {
    if p == sweep_policy(p) && p.last_access_expiry == Some(std::time::Duration::ZERO) {
        matrix_sdk::media::MediaRetentionPolicy::empty()
    } else {
        p
    }
}

/// The password stage for a request the server answered with its
/// interactive-auth flows. A single sign-on account may have no password
/// the server takes: said plainly (`what` it cannot do then), not as the
/// server's refusal of a wrong one.
fn password_auth(client: &Client, info: &matrix_sdk::ruma::api::client::uiaa::UiaaInfo, password: &str, what: &str) -> Result<AuthData> {
    if !takes_password(&info.flows) {
        bail!("this server does not take a password to {what}");
    }
    let localpart = client.user_id().context("no user id")?.localpart().to_owned();
    let mut auth = Password::new(UserIdentifier::Matrix(MatrixUserIdentifier::new(localpart)), password.to_owned());
    auth.session = info.session.clone();
    Ok(AuthData::Password(auth))
}

/// A second refusal after the password was given: the password was
/// wrong (the server answers with its interactive auth again), said so.
fn refused_password(e: matrix_sdk::Error) -> anyhow::Error {
    if e.as_uiaa_response().is_some() {
        anyhow!("the password was not accepted")
    } else {
        e.into()
    }
}

/// How a device's removal is confirmed, from the server's flows.
#[derive(Debug, PartialEq)]
enum RemovalStage {
    Password,
    /// single sign-on, on the server's fallback page in the browser
    Browser,
    None,
}

/// A typed password goes where a flow takes it; else a flow of the single
/// sign-on stage alone, which the fallback page finishes (an account that
/// has no password on a server that also takes them); else the password
/// is asked for if any flow takes one.
fn removal_stage(flows: &[matrix_sdk::ruma::api::client::uiaa::AuthFlow], password_given: bool) -> RemovalStage {
    use matrix_sdk::ruma::api::client::uiaa::AuthType;
    if password_given && takes_password(flows) {
        RemovalStage::Password
    } else if flows.iter().any(|f| f.stages == [AuthType::Sso]) {
        RemovalStage::Browser
    } else if takes_password(flows) {
        RemovalStage::Password
    } else {
        RemovalStage::None
    }
}

/// The homeserver's own fallback page for the single sign-on stage of an
/// interactive-auth session; built here, never taken from the server.
fn sso_fallback_url(homeserver: &url::Url, session: &str) -> String {
    let mut u = homeserver.clone();
    let path = format!("{}/_matrix/client/v3/auth/m.login.sso/fallback/web", u.path().trim_end_matches('/'));
    u.set_path(&path);
    u.set_fragment(None);
    u.query_pairs_mut().clear().append_pair("session", session);
    u.to_string()
}

/// A login without a password and with single sign-on: the server's own
/// page confirms a device's removal.
fn confirms_in_browser(types: &[matrix_sdk::ruma::api::client::session::get_login_types::v3::LoginType]) -> bool {
    use matrix_sdk::ruma::api::client::session::get_login_types::v3::LoginType;
    !types.iter().any(|t| matches!(t, LoginType::Password(_))) && types.iter().any(|t| matches!(t, LoginType::Sso(_)))
}

/// Whether one of the flows has a password stage.
fn takes_password(flows: &[matrix_sdk::ruma::api::client::uiaa::AuthFlow]) -> bool {
    use matrix_sdk::ruma::api::client::uiaa::AuthType;
    flows.iter().any(|f| f.stages.contains(&AuthType::Password))
}

/// The devices to log out for "remove all other devices": every one but
/// this phone's.
fn other_devices(all: Vec<OwnedDeviceId>, own: &matrix_sdk::ruma::DeviceId) -> Vec<OwnedDeviceId> {
    all.into_iter().filter(|d| d.as_str() != own.as_str()).collect()
}

/// A person's matrix.to link, as other apps make it (the ID unencoded:
/// "@" and ":" are allowed in the fragment).
pub(crate) fn user_link(user_id: &str) -> String {
    format!("https://matrix.to/#/{user_id}")
}

/// How many names a key export tries in one day (`name`, `name-2`, ...).
const KEY_EXPORT_NAMES: usize = 99;

/// A day for a file name, YYYY-MM-DD as the UI sends it; anything else
/// becomes "export".
pub(crate) fn export_day(day: &str) -> String {
    let ok = day.len() == 10 && day.chars().all(|c| c.is_ascii_digit() || c == '-');
    if ok { day.to_owned() } else { "export".to_owned() }
}

/// The exported keys file, read back from where it went: the very bytes
/// written, not empty, and a key export that opens with the passphrase.
/// How many keys it holds. Before a wipe, the only proof that the keys
/// survive it.
pub(crate) fn export_readable(path: &std::path::Path, written: &[u8], passphrase: &str) -> Result<usize> {
    let back = zeroize::Zeroizing::new(std::fs::read(path).context("the exported keys could not be read back")?);
    if back.is_empty() || back.as_slice() != written {
        bail!("the exported keys file does not read back as written");
    }
    let keys = matrix_sdk_base::crypto::decrypt_room_key_export(std::io::Cursor::new(back.as_slice()), passphrase)
        .map_err(|e| anyhow!("the exported keys do not open with the passphrase: {e}"))?;
    Ok(keys.len())
}

/// The note beside the keys of "Export keys and log out": what logging in
/// elsewhere needs besides the password. No password, no token.
pub(crate) fn session_note(user: &str, homeserver: &str, device: &str, keys_file: &str, keys: usize, day: &str) -> String {
    format!(
        "Rustrx: exported session of {user}, {day}\n\
         \n\
         Matrix ID: {user}\n\
         Homeserver: {homeserver}\n\
         Logged out device: {device}\n\
         Room keys: {keys_file} ({keys} keys), beside this note, protected by the passphrase you typed\n\
         \n\
         To read your encrypted messages in another app: log in there with your Matrix ID and password,\n\
         then import the room keys file with the passphrase (in Rustrx: Settings, Account, Room keys).\n\
         This note holds no password and no access token; the session it came from is logged out.\n"
    )
}

/// `name`, then `stem-2.ext` up to `stem-<count>.ext`.
pub(crate) fn numbered_names(name: &str, count: usize) -> Vec<String> {
    let (stem, ext) = match name.rfind('.') {
        Some(i) if i > 0 => (&name[..i], &name[i..]),
        _ => (name, ""),
    };
    std::iter::once(name.to_owned()).chain((2..=count).map(|n| format!("{stem}-{n}{ext}"))).collect()
}

/// A device's new name as it is sent: trimmed, None when nothing is left.
fn device_name(name: &str) -> Option<&str> {
    Some(name.trim()).filter(|n| !n.is_empty())
}

#[cfg(test)]
mod tests {
    use super::*;
    use matrix_sdk::media::MediaRetentionPolicy;

    #[test]
    fn media_preview_config_as_the_ui_gets_it() {
        use matrix_sdk::ruma::events::media_preview_config::{InviteAvatars, MediaPreviewConfigEventContent, MediaPreviews};
        let none = media_preview_json(None);
        assert!(none["media_previews"].is_null() && none["invite_avatars"].is_null());
        assert!(invite_avatars_shown(None));
        let c = MediaPreviewConfigEventContent::new()
            .media_previews(Some(MediaPreviews::Private))
            .invite_avatars(Some(InviteAvatars::Off));
        let v = media_preview_json(Some(&c));
        assert_eq!(v["media_previews"], "private");
        assert_eq!(v["invite_avatars"], "off");
        assert!(!invite_avatars_shown(Some(&c)));
        // an unknown value counts as off (MSC4278)
        let odd = MediaPreviewConfigEventContent::new()
            .media_previews(Some(MediaPreviews::from("sometimes")))
            .invite_avatars(Some(InviteAvatars::from("maybe")));
        let v = media_preview_json(Some(&odd));
        assert_eq!(v["media_previews"], "off");
        assert_eq!(v["invite_avatars"], "off");
        assert!(!invite_avatars_shown(Some(&odd)));
        let on = MediaPreviewConfigEventContent::new().invite_avatars(Some(InviteAvatars::On));
        assert!(invite_avatars_shown(Some(&on)));
        // set but without invite_avatars: shown
        let previews_only = MediaPreviewConfigEventContent::new().media_previews(Some(MediaPreviews::Off));
        assert!(invite_avatars_shown(Some(&previews_only)));
    }

    #[test]
    fn clear_media_sweeps_everything_and_puts_the_policy_back() {
        // Planted-bug: a sweep that keeps the cleanup frequency, or a leftover
        // sweep policy put back as it is
        let empty = MediaRetentionPolicy::empty();
        let sweep = sweep_policy(empty);
        assert!(sweep.has_limitations());
        assert_eq!(sweep.cleanup_frequency, None);
        let now = std::time::SystemTime::now();
        assert!(sweep.has_content_expired(now, now));
        assert_eq!(kept_retention_policy(empty), empty);
        assert_eq!(kept_retention_policy(sweep), empty);
        let default = MediaRetentionPolicy::default();
        assert_eq!(kept_retention_policy(default), default);
        assert!(sweep_policy(default).has_content_expired(now, now));
    }

    /// A second export the same day gets `-2`, then `-3`; a name without
    /// an extension too. Planted-bug: start the numbers at 1.
    #[test]
    fn key_exports_of_one_day_are_numbered() {
        let names = numbered_names("rustrx-keys-2026-11-27.txt", KEY_EXPORT_NAMES);
        assert_eq!(names[0], "rustrx-keys-2026-11-27.txt");
        assert_eq!(names[1], "rustrx-keys-2026-11-27-2.txt");
        assert_eq!(names[2], "rustrx-keys-2026-11-27-3.txt");
        assert_eq!(names.len(), KEY_EXPORT_NAMES);
        assert_eq!(numbered_names("keys", 3), vec!["keys", "keys-2", "keys-3"]);
        assert_eq!(numbered_names(".keys", 2), vec![".keys", ".keys-2"]);
    }

    /// Export and wipe deletes nothing unless the keys file reads back as
    /// written and opens with the passphrase. Planted bugs: skip the
    /// comparison (a cut file passes), skip the decryption (a wrong
    /// passphrase passes), accept an empty file.
    #[test]
    fn the_wipe_waits_for_a_readable_export() {
        let dir = std::env::temp_dir().join(format!("rustrx-export-wipe-{}", std::process::id()));
        std::fs::create_dir_all(&dir).unwrap();
        let file = dir.join("keys.txt");
        let export = matrix_sdk_base::crypto::encrypt_room_key_export(&[], "correct horse", 1000).unwrap();
        std::fs::write(&file, export.as_bytes()).unwrap();
        assert_eq!(export_readable(&file, export.as_bytes(), "correct horse").unwrap(), 0);
        assert!(export_readable(&file, export.as_bytes(), "wrong").is_err(), "another passphrase");
        let cut = &export.as_bytes()[..export.len() / 2];
        std::fs::write(&file, cut).unwrap();
        assert!(export_readable(&file, export.as_bytes(), "correct horse").is_err(), "a cut file");
        assert!(export_readable(&file, cut, "correct horse").is_err(), "cut, even when that was written");
        std::fs::write(&file, b"").unwrap();
        assert!(export_readable(&file, b"", "correct horse").is_err(), "an empty file");
        std::fs::remove_file(&file).unwrap();
        assert!(export_readable(&file, export.as_bytes(), "correct horse").is_err(), "no file");
        std::fs::remove_dir_all(&dir).ok();
    }

    /// The note names the account and the keys file and holds no secret.
    /// Planted-bug: put the access token in.
    #[test]
    fn the_session_note_holds_no_secret() {
        let note = session_note("@a:example.org", "https://matrix.example.org/", "ABCDEF", "rustrx-keys-2026-12-08.txt", 12, "2026-12-08");
        assert!(note.contains("Matrix ID: @a:example.org"));
        assert!(note.contains("Homeserver: https://matrix.example.org/"));
        assert!(note.contains("rustrx-keys-2026-12-08.txt (12 keys)"));
        assert!(!note.to_lowercase().contains("token:"), "{note}");
        assert_eq!(export_day("2026-12-08"), "2026-12-08");
        assert_eq!(export_day("../x"), "export");
    }

    /// The password is tried where a flow has its stage, in any of the
    /// flows; a single sign-on account's are said plainly instead.
    /// Planted-bug: `flows.iter().all(..)`, or `.first()` only.
    #[test]
    fn the_password_is_tried_where_a_flow_takes_it() {
        use matrix_sdk::ruma::api::client::uiaa::{AuthFlow, AuthType};
        assert!(takes_password(&[AuthFlow::new(vec![AuthType::Password])]));
        assert!(takes_password(&[AuthFlow::new(vec![AuthType::Sso]), AuthFlow::new(vec![AuthType::Password])]));
        assert!(!takes_password(&[AuthFlow::new(vec![AuthType::Sso])]));
        assert!(!takes_password(&[]));
    }

    /// A typed password where a flow takes it, the browser where only
    /// single sign-on does (or no password was typed and it alone is
    /// offered besides), nothing for stages Rustrx cannot do.
    /// Planted-bug: prefer the browser over a typed password, or take a
    /// flow that has the single sign-on stage among others.
    #[test]
    fn a_removal_goes_where_the_server_confirms_it() {
        use matrix_sdk::ruma::api::client::uiaa::{AuthFlow, AuthType};
        let pw = AuthFlow::new(vec![AuthType::Password]);
        let sso = AuthFlow::new(vec![AuthType::Sso]);
        assert_eq!(removal_stage(&[sso.clone()], false), RemovalStage::Browser);
        assert_eq!(removal_stage(&[sso.clone()], true), RemovalStage::Browser);
        assert_eq!(removal_stage(&[pw.clone(), sso.clone()], true), RemovalStage::Password);
        assert_eq!(removal_stage(&[pw.clone(), sso.clone()], false), RemovalStage::Browser);
        assert_eq!(removal_stage(&[pw.clone()], false), RemovalStage::Password);
        assert_eq!(removal_stage(&[AuthFlow::new(vec![AuthType::Sso, AuthType::Terms])], false), RemovalStage::None);
        assert_eq!(removal_stage(&[], false), RemovalStage::None);
    }

    /// The page is the homeserver's own, under its path, with the session
    /// as one encoded parameter. Planted-bug: append "?session=" + session
    /// unencoded, or drop the homeserver's path.
    #[test]
    fn the_sign_in_page_is_the_homeservers_own() {
        let hs = url::Url::parse("https://matrix.example.org/").unwrap();
        assert_eq!(sso_fallback_url(&hs, "abc"),
                   "https://matrix.example.org/_matrix/client/v3/auth/m.login.sso/fallback/web?session=abc");
        let sub = url::Url::parse("https://example.org/matrix?x=1#f").unwrap();
        assert_eq!(sso_fallback_url(&sub, "a&b=c#d"),
                   "https://example.org/matrix/_matrix/client/v3/auth/m.login.sso/fallback/web?session=a%26b%3Dc%23d");
    }

    /// Planted-bug: `any` password login type counts as none.
    #[test]
    fn only_a_server_without_password_login_confirms_in_the_browser() {
        use matrix_sdk::ruma::api::client::session::get_login_types::v3::{LoginType, PasswordLoginType, SsoLoginType};
        let pw = LoginType::Password(PasswordLoginType::new());
        let sso = LoginType::Sso(SsoLoginType::new());
        assert!(confirms_in_browser(&[sso.clone()]));
        assert!(!confirms_in_browser(&[pw.clone(), sso.clone()]));
        assert!(!confirms_in_browser(&[pw]));
        assert!(!confirms_in_browser(&[]));
    }

    /// Every device but this phone's goes, this phone never.
    /// Planted-bug: `!=` turned into `==` (only this phone logged out).
    #[test]
    fn remove_all_others_keeps_this_phone() {
        let ids: Vec<OwnedDeviceId> = vec!["AAA".into(), "OWN".into(), "BBB".into()];
        let own: OwnedDeviceId = "OWN".into();
        let others = other_devices(ids, &own);
        assert_eq!(others, vec![OwnedDeviceId::from("AAA"), OwnedDeviceId::from("BBB")]);
        assert!(other_devices(vec!["OWN".into()], &own).is_empty());
    }

    /// The link other apps open as a person. Planted-bug: a room's "!"
    /// or the old "#/user/" path.
    #[test]
    fn own_link_is_the_matrix_to_person_link() {
        assert_eq!(user_link("@rustrx-dev:tchncs.de"), "https://matrix.to/#/@rustrx-dev:tchncs.de");
    }

    /// Planted-bug: send the name untrimmed (a blank name is taken).
    #[test]
    fn a_device_name_is_trimmed_and_never_blank() {
        assert_eq!(device_name("  Jolla C2 "), Some("Jolla C2"));
        assert_eq!(device_name("   "), None);
        assert_eq!(device_name(""), None);
    }
}

/// The account data of the server's invite rules (MSC4380, stable name).
const INVITE_RULES_TYPE: &str = "m.invite_permission_config";

/// The server offers invite rules: its versions name MSC4380 (the
/// unstable flag, or ".stable" for the stable event type; matrix.org and
/// tchncs.de send "org.matrix.msc4380.stable", 12-07). The unstable-only
/// event (block_all) is not written.
fn invite_rules_offered<'a>(features: impl Iterator<Item = &'a str>) -> bool {
    features.into_iter().any(|f| f == "org.matrix.msc4380.stable")
}

/// Whether the rule turns every invitation away: default_action "block";
/// anything else (missing, unknown) lets them in, as the spec says.
fn invite_rules_block(content: &Value) -> bool {
    content.get("default_action").and_then(Value::as_str) == Some("block")
}

#[cfg(test)]
mod invite_rules_tests {
    use super::*;

    /// Only the stable flag counts; "block" alone blocks.
    /// Planted-bugs: accept "org.matrix.msc4380" (whose event is the
    /// unstable block_all), or read any default_action as a block.
    #[test]
    fn invite_rules_read_as_the_spec_says() {
        assert!(invite_rules_offered(["v1.17", "org.matrix.msc4380.stable"].into_iter()));
        assert!(!invite_rules_offered(["org.matrix.msc4380"].into_iter()));
        assert!(!invite_rules_offered(std::iter::empty()));
        assert!(invite_rules_block(&json!({"default_action": "block"})));
        assert!(!invite_rules_block(&json!({"default_action": "allow"})));
        assert!(!invite_rules_block(&json!({})));
        assert!(!invite_rules_block(&json!({"default_action": 3})));
    }
}
