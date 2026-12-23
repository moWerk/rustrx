// SPDX-License-Identifier: GPL-3.0-or-later
//! Rooms: joining, leaving and making them, their settings, members and
//! the search for people and public rooms. (part of `impl Core`; spaces,
//! previews and join rules are in spaces.rs)

use super::*;
use matrix_sdk::ruma::directory::RoomTypeFilter;
use matrix_sdk::ruma::room::RoomType;
use matrix_sdk::ruma::events::tag::{TagInfo, TagName, Tags, UserTagName};
use matrix_sdk::ruma::events::space::{child::SpaceChildEventContent, parent::SpaceParentEventContent};
use matrix_sdk::ruma::{OwnedRoomOrAliasId, OwnedServerName, RoomAliasId};
use std::str::FromStr;
use std::collections::HashSet;

impl Core {
    /// The room's own notification rule, "default" without one: "notification_mode".
    pub(crate) async fn notification_mode(&self, room_id: &str) -> Result<()> {
        let room = self.room(room_id).await?;
        let client = self.client().await?;
        let settings = client.notification_settings().await;
        let mode = match settings.get_user_defined_room_notification_mode(room.room_id()).await {
            Some(RoomNotificationMode::AllMessages) => "all",
            Some(RoomNotificationMode::MentionsAndKeywordsOnly) => "mentions",
            Some(RoomNotificationMode::Mute) => "mute",
            None => "default",
        };
        self.emit(json!({"ev": "notification_mode", "room_id": room.room_id().as_str(), "mode": mode}));
        Ok(())
    }

    /// The account's notification rules as the server keeps them, now and
    /// whenever they change: "account_notifications". With the master rule
    /// on (another client's "notifications for this account" off) the server
    /// notifies of nothing, and Rustrx showed nothing, with no hint why
    /// (davodego, 2026-11-21: push arrived, only as badge updates).
    pub(crate) async fn account_notifications_task(&'static self, client: Client) {
        let settings = client.notification_settings().await;
        let mut changes = settings.subscribe_to_changes();
        loop {
            self.report_account_notifications(&settings).await;
            match changes.recv().await {
                Ok(()) | Err(tokio::sync::broadcast::error::RecvError::Lagged(_)) => {}
                Err(tokio::sync::broadcast::error::RecvError::Closed) => break,
            }
        }
    }

    /// The account's rules from one copy of the SDK's ruleset: the master
    /// rule, the defaults, each switch's rule, the keywords, and every rule
    /// as the push rules editor lists it (`ruleset`), so the switches and
    /// the editor never disagree.
    async fn report_account_notifications(&self, settings: &matrix_sdk::notification_settings::NotificationSettings) {
        use matrix_sdk::notification_settings::{IsEncrypted, IsOneToOne};
        use matrix_sdk::ruma::push::{PredefinedOverrideRuleId, RuleKind};
        let ruleset = ruleset_json(&serde_json::to_value(settings.ruleset().await).unwrap_or(Value::Null));
        let muted = rule_enabled(&ruleset, RuleKind::Override.as_str(), PredefinedOverrideRuleId::Master.as_str()).unwrap_or(false);
        let name = |m: RoomNotificationMode| match m {
            RoomNotificationMode::AllMessages => "all",
            RoomNotificationMode::MentionsAndKeywordsOnly => "mentions",
            RoomNotificationMode::Mute => "mute",
        };
        let dm = name(settings.get_default_room_notification_mode(IsEncrypted::Yes, IsOneToOne::Yes).await);
        let group = name(settings.get_default_room_notification_mode(IsEncrypted::Yes, IsOneToOne::No).await);
        // each switch's rule, null where the server has none of that name
        let mut rules = serde_json::Map::new();
        for name in PUSH_RULE_SWITCHES {
            let (kind, id) = push_rule_of(name).expect("a known switch");
            let on = rule_enabled(&ruleset, kind.as_str(), id).map(|enabled| switch_on(name, enabled));
            rules.insert((*name).to_owned(), on.into());
        }
        let keywords: Vec<String> = settings.enabled_keywords().await.into_iter().collect();
        tracing::info!(enabled = !muted, dm, group, ?rules, keywords = keywords.len(), all = ruleset.len(), "push rules of the account");
        let mut ev = json!({"ev": "account_notifications", "enabled": !muted, "dm": dm, "group": group, "keywords": keywords, "ruleset": ruleset});
        ev.as_object_mut().expect("an object").extend(rules);
        self.emit(ev);
    }

    pub(crate) async fn set_account_notifications(&self, enabled: bool) -> Result<()> {
        use matrix_sdk::ruma::push::{PredefinedOverrideRuleId, RuleKind};
        let client = self.client().await?;
        let settings = client.notification_settings().await;
        settings
            .set_push_rule_enabled(RuleKind::Override, PredefinedOverrideRuleId::Master.as_str(), !enabled)
            .await?;
        self.report_account_notifications(&settings).await;
        Ok(())
    }

    /// The account's default for direct chats ("dm") or groups ("group"),
    /// for encrypted and unencrypted rooms alike (the SDK keeps a rule for
    /// each, and reads the encrypted one back).
    pub(crate) async fn set_default_notification_mode(&self, kind: &str, mode: &str) -> Result<()> {
        use matrix_sdk::notification_settings::{IsEncrypted, IsOneToOne};
        let one_to_one = match kind {
            "dm" => IsOneToOne::Yes,
            "group" => IsOneToOne::No,
            _ => bail!("no such kind of room: {kind}"),
        };
        let client = self.client().await?;
        let settings = client.notification_settings().await;
        for encrypted in [IsEncrypted::Yes, IsEncrypted::No] {
            let mode = match mode {
                "all" => RoomNotificationMode::AllMessages,
                "mentions" => RoomNotificationMode::MentionsAndKeywordsOnly,
                _ => bail!("no such default: {mode}"),
            };
            settings.set_default_room_notification_mode(encrypted, one_to_one, mode).await?;
        }
        self.report_account_notifications(&settings).await;
        Ok(())
    }

    /// One of the server's rules behind a switch (PUSH_RULE_SWITCHES).
    pub(crate) async fn set_push_rule(&self, rule: &str, enabled: bool) -> Result<()> {
        let (kind, id) = push_rule_of(rule).with_context(|| format!("no such rule: {rule}"))?;
        let client = self.client().await?;
        let settings = client.notification_settings().await;
        settings.set_push_rule_enabled(kind, id, switch_on(rule, enabled)).await?;
        tracing::info!(rule, enabled, "push rule set");
        self.report_account_notifications(&settings).await;
        Ok(())
    }

    /// Any of the account's rules on or off (the push rules editor): by
    /// its kind and id, as the ruleset lists it.
    pub(crate) async fn set_rule_enabled(&self, kind: &str, rule_id: &str, enabled: bool) -> Result<()> {
        use matrix_sdk::ruma::push::RuleKind;
        if !RULE_KINDS.contains(&kind) {
            bail!("no such kind of rule: {kind}");
        }
        let client = self.client().await?;
        let settings = client.notification_settings().await;
        settings.set_push_rule_enabled(RuleKind::from(kind), rule_id, enabled).await?;
        tracing::info!(kind, enabled, "push rule set");
        self.report_account_notifications(&settings).await;
        // a room's own rule may mute or unmute it: its row anew (as above)
        self.rooms_resync();
        Ok(())
    }

    /// A keyword as a content rule on the server: a message with it
    /// notifies and counts as a mention, in every app of the account.
    pub(crate) async fn add_keyword(&self, keyword: &str) -> Result<()> {
        let keyword = keyword_of(keyword).context("an empty keyword")?;
        let client = self.client().await?;
        let settings = client.notification_settings().await;
        settings.add_keyword(keyword).await?;
        self.report_account_notifications(&settings).await;
        Ok(())
    }

    pub(crate) async fn remove_keyword(&self, keyword: &str) -> Result<()> {
        let client = self.client().await?;
        let settings = client.notification_settings().await;
        settings.remove_keyword(keyword).await?;
        self.report_account_notifications(&settings).await;
        Ok(())
    }

    /// "all", "mentions", "mute"; anything else goes back to the account's rule.
    ///
    /// The room's rule (its id is the room id) is switched on after it is
    /// written: a server keeps a rule that was switched off (the push rules
    /// editor here, or another client) switched off when the same rule is
    /// written again (Synapse: the enable row is inserted ON CONFLICT DO
    /// NOTHING), and the SDK writes the rule but never its switch. So
    /// "Muted" seemed set and was back at the next sync (Cahoots, 2026-12-21).
    pub(crate) async fn set_notification_mode(&self, room_id: &str, mode: &str) -> Result<()> {
        let room = self.room(room_id).await?;
        let client = self.client().await?;
        let settings = client.notification_settings().await;
        let id = room.room_id();
        match room_mode_of(mode) {
            Some((m, kind)) => {
                settings.set_room_notification_mode(id, m).await?;
                settings.set_push_rule_enabled(kind, id.as_str(), true).await?;
            }
            None => settings.delete_user_defined_room_rules(id).await?,
        }
        // the row's "muted" is read when the row is built: the list built
        // anew, so "Hide muted" takes the room at once, not at its next
        // event (mo, 2026-12-23: a quiet room stayed until opened again)
        self.rooms_resync();
        self.notification_mode(room_id).await
    }

    pub(crate) async fn set_favourite(&self, room_id: &str, value: bool) -> Result<()> {
        let room = self.room(room_id).await?;
        room.set_is_favourite(value, None).await?;
        Ok(())
    }

    /// The room stays unread until it is read again: a receipt (the SDK
    /// clears the flag with it) or mark_read.
    pub(crate) async fn mark_unread(&self, room_id: &str) -> Result<()> {
        let room = self.room(room_id).await?;
        room.set_unread_flag(true).await?;
        Ok(())
    }

    pub(crate) async fn set_low_priority(&self, room_id: &str, value: bool) -> Result<()> {
        let room = self.room(room_id).await?;
        room.set_is_low_priority(value, None).await?;
        Ok(())
    }

    /// The room as a direct chat (the account's m.direct) or not. Marking
    /// needs one other member: the SDK names every member as the chat's
    /// person, and a group's would all count as one. The row's `is_dm`
    /// follows once the sync brings the change back.
    pub(crate) async fn set_is_direct(&self, room_id: &str, value: bool) -> Result<()> {
        let room = self.room(room_id).await?;
        if room.state() != RoomState::Joined || room.is_space() {
            bail!("{room_id} is no joined room");
        }
        if value && room.active_members_count() > 2 {
            bail!("only a room with one other member can be a direct chat");
        }
        room.set_is_direct(value).await?;
        tracing::info!(value, "direct chat mark set");
        Ok(())
    }

    /// A tag of one's own on the room (m.tag "u.<name>", as Element names
    /// its sections), put on or taken off; the row's `tags` follow with
    /// the sync, on every device of the account.
    pub(crate) async fn set_room_tag(&self, room_id: &str, tag: &str, value: bool) -> Result<()> {
        let name = user_tag(tag)?;
        let room = self.room(room_id).await?;
        if value {
            room.set_tag(TagName::User(name), TagInfo::new()).await?;
        } else {
            room.remove_tag(TagName::User(name)).await?;
        }
        Ok(())
    }

    pub(crate) async fn join_room(&self, room_id: &str) -> Result<()> {
        let room = self.room(room_id).await?;
        room.join().await?;
        Ok(())
    }

    pub(crate) async fn leave_room(&self, room_id: &str) -> Result<()> {
        let room = self.room(room_id).await?;
        let invited = room.state() == RoomState::Invited;
        room.leave().await?;
        if invited {
            self.remember_declined(&room);
        }
        Ok(())
    }

    /// A forgotten room's note goes with it
    fn unnote_declined(&self, room_id: &str) {
        let path = self.data_dir.join(DECLINED_FILE);
        if path.exists() {
            declined_change(&path, |d| { d.remove(room_id); });
        }
    }

    /// A declined invitation noted in DECLINED_FILE: the store may hold no
    /// member event of ours for it after a restart (seen on the C2, 0.9.4
    /// test of D12), and left_rooms then has nothing to tell it by.
    fn remember_declined(&self, room: &Room) {
        let id = room.room_id().to_string();
        declined_change(&self.data_dir.join(DECLINED_FILE), |d| { d.insert(id); });
    }

    /// The rooms this account left or was removed from, as the store
    /// knows them (rooms left on this login, or reported left by the
    /// server since): "left_rooms", the latest left first. Left spaces are
    /// listed too (`is_space`, 0.9.3: else a left space could never be
    /// forgotten in the app). Invitations we declined are not (declined_invite).
    pub(crate) async fn left_rooms(&self) -> Result<()> {
        use matrix_sdk::deserialized_responses::RawAnySyncOrStrippedState;
        use matrix_sdk::ruma::events::StateEventType;
        let client = self.client().await?;
        let own = client.user_id().context("no user id")?.to_owned();
        let dir = self.data_dir.join(AVATAR_DIR);
        let declined_path = self.data_dir.join(DECLINED_FILE);
        let declined = declined_load(&declined_path);
        // notes no longer needed: the room joined since, or listed again.
        // A room the SDK does not know keeps its note: right after the
        // decline it is gone from the rooms until a restart brings it back
        // as left (9418 test on the C2)
        let mut stale = HashSet::new();
        let mut rows = Vec::new();
        for room in client.rooms() {
            let noted = declined.contains(room.room_id().as_str());
            if noted && room.state() == RoomState::Joined {
                stale.insert(room.room_id().to_string());
            }
            if !matches!(room.state(), RoomState::Left | RoomState::Banned) {
                continue;
            }
            let member = match room.get_state_event(StateEventType::RoomMember, own.as_str()).await {
                Ok(Some(RawAnySyncOrStrippedState::Sync(raw))) => raw_value(&raw),
                _ => Value::Null,
            };
            if declined_invite(&member, own.as_str()) || (noted && still_noted(&member, own.as_str())) {
                continue;
            }
            if noted {
                stale.insert(room.room_id().to_string());
            }
            let avatar = avatar_file(&dir, &room);
            let avatar = avatar.exists().then(|| avatar.to_string_lossy().into_owned());
            let mut row = left_room_json(&member, own.as_str());
            row["room_id"] = json!(room.room_id().as_str());
            row["name"] = json!(room_name(&room));
            row["avatar_path"] = json!(avatar);
            row["alias"] = json!(room.canonical_alias().map(|a| a.to_string()));
            row["is_dm"] = json!(room.is_direct().await.unwrap_or(false));
            row["is_space"] = json!(room.is_space());
            row["join_rule"] = json!(join_rule_name(room.join_rule().as_ref()));
            row["via"] = json!(room.room_id().server_name().map(|s| vec![s.to_string()]).unwrap_or_default());
            rows.push(row);
        }
        rows.sort_by_key(|r| std::cmp::Reverse(r["left_ts"].as_u64().unwrap_or(0)));
        if !stale.is_empty() {
            declined_change(&declined_path, |d| d.retain(|id| !stale.contains(id)));
        }
        self.emit(json!({"ev": "left_rooms", "rooms": rows}));
        Ok(())
    }

    /// A left room forgotten on the server, and so in the store: "forgotten",
    /// then "left_rooms" again.
    pub(crate) async fn forget_room(&self, room_id: &str) -> Result<()> {
        let room = self.room(room_id).await?;
        room.forget().await?;
        self.unnote_declined(room.room_id().as_str());
        tracing::info!("left room forgotten");
        self.emit(json!({"ev": "forgotten", "room_id": room.room_id().as_str()}));
        self.left_rooms().await
    }

    /// Left rooms forgotten one after the other (the archive cleared): a
    /// room that is not left (rejoined meanwhile) is skipped, one that
    /// fails does not stop the rest. "forgotten" for each, "left_rooms"
    /// once, then an error naming how many failed.
    pub(crate) async fn forget_rooms(&self, room_ids: &[String]) -> Result<()> {
        let client = self.client().await?;
        let (mut done, mut failed) = (0usize, 0usize);
        for id in room_ids {
            let Some(room) = RoomId::parse(id).ok().and_then(|r| client.get_room(&r)) else {
                failed += 1;
                continue;
            };
            if !matches!(room.state(), RoomState::Left | RoomState::Banned) {
                continue;
            }
            match room.forget().await {
                Ok(()) => {
                    done += 1;
                    self.unnote_declined(room.room_id().as_str());
                    self.emit(json!({"ev": "forgotten", "room_id": room.room_id().as_str()}));
                }
                Err(e) => {
                    failed += 1;
                    tracing::info!("forget: {e}");
                }
            }
        }
        tracing::info!(done, failed, "left rooms forgotten");
        self.left_rooms().await?;
        if failed > 0 {
            bail!("{failed} rooms could not be forgotten");
        }
        Ok(())
    }

    /// An invitation declined and its sender ignored. The sender is the
    /// invitation's own (invite_details), never a name the UI has; one's
    /// own invitation to oneself is only declined. "ignored_users" after.
    pub(crate) async fn decline_and_block(&self, room_id: &str) -> Result<()> {
        let room = self.room(room_id).await?;
        if room.state() != RoomState::Invited {
            bail!("{room_id} is no invitation");
        }
        let inviter = room.invite_details().await?.inviter_id;
        room.leave().await?;
        self.remember_declined(&room);
        let client = room.client();
        if Some(inviter.as_ref()) != client.user_id() {
            client.account().ignore_user(&inviter).await?;
            tracing::info!("invitation declined, its sender ignored");
        }
        self.ignored_users().await
    }

    /// One's own name and picture in a room, as its member event has
    /// them: "own_room_profile".
    pub(crate) async fn own_room_profile(&self, room_id: &str) -> Result<()> {
        let room = self.room(room_id).await?;
        let content = own_member_content(&room).await?;
        self.emit_own_room_profile(&room, &content).await
    }

    /// A name for this room only: the own member event with it (blank: the
    /// profile's name again). Other clients show it in this room; a later
    /// change of the profile's name puts the profile's here too (servers
    /// send it to every joined room).
    pub(crate) async fn set_own_room_name(&self, room_id: &str, name: &str) -> Result<()> {
        let room = self.room(room_id).await?;
        let name = match name.trim() {
            "" => room.client().account().get_display_name().await?,
            n => Some(n.to_owned()),
        };
        let content = member_content_with(&own_member_content(&room).await?, "displayname", name.as_deref());
        room.send_state_event_raw("m.room.member", room.own_user_id().as_str(), &content).await?;
        tracing::info!("own name in the room set");
        self.emit_own_room_profile(&room, &content).await
    }

    /// A picture for this room only, from a prepared file (none: the
    /// profile's picture again), as for the name.
    pub(crate) async fn set_own_room_avatar(&self, room_id: &str, path: Option<&str>) -> Result<()> {
        let room = self.room(room_id).await?;
        let client = room.client();
        let url = match path {
            Some(path) => {
                let data = tokio::fs::read(path).await?;
                let mime = mime_guess::from_path(path).first_or(mime::IMAGE_JPEG);
                let url = client.media().upload(&mime, data, None).await?.content_uri.to_string();
                super::checks::remove_if_made_for_sending(std::path::Path::new(path)).await;
                Some(url)
            }
            None => client.account().get_avatar_url().await?.map(|u| u.to_string()),
        };
        let content = member_content_with(&own_member_content(&room).await?, "avatar_url", url.as_deref());
        room.send_state_event_raw("m.room.member", room.own_user_id().as_str(), &content).await?;
        tracing::info!("own picture in the room set");
        self.emit_own_room_profile(&room, &content).await
    }

    /// "own_room_profile" from the member event's `content`: `name` and the
    /// picture's cached file (`avatar_path`) as the room shows them, the
    /// profile's name (`global_name`), and whether each is the room's own
    /// (`own_name`, `own_avatar`: it differs from the profile's).
    async fn emit_own_room_profile(&self, room: &Room, content: &Value) -> Result<()> {
        let client = room.client();
        let global_name = client.account().get_display_name().await.ok().flatten();
        let global_avatar = client.account().get_avatar_url().await.ok().flatten().map(|u| u.to_string());
        let name = content.get("displayname").and_then(Value::as_str);
        let avatar = content.get("avatar_url").and_then(Value::as_str).filter(|u| u.starts_with("mxc://"));
        let avatar_path = match avatar {
            Some(mxc) => self.member_avatar_file(&client, mxc).await,
            None => None,
        };
        self.emit(json!({"ev": "own_room_profile", "room_id": room.room_id().as_str(),
                         "name": name, "global_name": global_name, "own_name": name != global_name.as_deref(),
                         "avatar_path": avatar_path, "own_avatar": avatar != global_avatar.as_deref()}));
        Ok(())
    }

    /// A member's picture as a file, cached as a message sender's is
    /// (one file per mxc, sender_avatar_file); none where it cannot be had.
    async fn member_avatar_file(&self, client: &Client, mxc: &str) -> Option<String> {
        let file = crate::serialize::sender_avatar_file(&self.data_dir.join(AVATAR_DIR), mxc);
        if !file.exists() {
            let request = MediaRequestParameters {
                source: MediaSource::Plain(OwnedMxcUri::from(mxc)),
                format: MediaFormat::Thumbnail(MediaThumbnailSettings::new(ROOM_AVATAR_PX.into(), ROOM_AVATAR_PX.into())),
            };
            let bytes = match client.media().get_media_content(&request, true).await {
                Ok(b) => b,
                Err(e) => {
                    tracing::info!("own room picture: {e}");
                    return None;
                }
            };
            // only a picture Rustrx draws is kept (audit UC2)
            crate::core::timeline::picture_extension(&bytes)?;
            if crate::core::media_cache::write_whole(&file, &bytes, &file.with_extension("part")).await.is_err() {
                return None;
            }
        }
        Some(file.to_string_lossy().into_owned())
    }

    /// A room id or alias, with the servers that know it; answered by "joined".
    /// The join itself is bounded: a room on a far server may take a while,
    /// but the SDK alone retried a refusal for as long as the app ran.
    pub(crate) async fn join_by_id_or_alias(&self, id: &str, via: &Option<Vec<String>>) -> Result<()> {
        let room = self.join_quietly(id, via).await?;
        self.emit(json!({"ev": "joined", "room_id": room.room_id().as_str()}));
        Ok(())
    }

    /// join_by_id_or_alias's join without its "joined", which pages take
    /// as their own join (post_log's).
    async fn join_quietly(&self, id: &str, via: &Option<Vec<String>>) -> Result<Room> {
        let client = self.client().await?;
        let id = RoomOrAliasId::parse(id.trim())?;
        let mut servers = spaces::servers(via);
        let target = Self::look_up_briefly(&client, &id, &mut servers).await?;
        let room = tokio::time::timeout(JOIN_TIMEOUT, client.join_room_by_id_or_alias(&target, &servers))
            .await
            .map_err(|_| anyhow!("joining {id}: your server did not finish the join in time"))??;
        Ok(room)
    }

    /// The debug log (anonymised by the UI) into the testing room: joined
    /// first where the account is no member yet, then sent as a text file
    /// with the user's note as its caption. Awaited, not through the send
    /// queue: the UI says it was posted only once it was, and why not
    /// otherwise; an error's message begins with "joining:" or "upload:".
    /// Answered by "log_posted".
    pub(crate) async fn post_log(&self, target: &str, path: &str, caption: Option<&str>) -> Result<()> {
        use std::future::IntoFuture;
        // read first: a file that cannot be sent must not leave the user
        // joined to a public room with nothing posted
        let path = std::path::Path::new(path);
        let data = tokio::fs::read(path).await.map_err(|e| anyhow!("upload: cannot read {}: {e}", path.display()))?;
        if data.is_empty() {
            bail!("upload: {} is empty", path.display());
        }
        let client = self.client().await?;
        let id = RoomOrAliasId::parse(target.trim()).map_err(|e| anyhow!("joining: {e}"))?;
        let mut servers = Vec::new();
        let resolved = Self::look_up_briefly(&client, &id, &mut servers).await.map_err(|e| anyhow!("joining: {e:#}"))?;
        let room_id = RoomId::parse(resolved.as_str()).map_err(|e| anyhow!("joining: {e}"))?;
        let room = match client.get_room(&room_id).filter(|r| r.state() == RoomState::Joined) {
            Some(room) => room,
            None => {
                tracing::info!(room = %room_id, "post_log: joining first");
                let via: Vec<String> = servers.iter().map(|s| s.to_string()).collect();
                self.join_quietly(room_id.as_str(), &Some(via)).await.map_err(|e| anyhow!("joining: {e:#}"))?
            }
        };
        let name = path.file_name().map(|n| n.to_string_lossy().into_owned()).unwrap_or_else(|| "rustrx-log.txt".to_owned());
        let caption = caption.map(str::trim).filter(|c| !c.is_empty()).map(TextMessageEventContent::markdown);
        let config = matrix_sdk::attachment::AttachmentConfig::new().caption(caption);
        // bounded: the SDK retries a failing request without end
        let sent = tokio::time::timeout(POST_LOG_TIMEOUT, room.send_attachment(name, &mime::TEXT_PLAIN_UTF_8, data, config).into_future())
            .await
            .map_err(|_| anyhow!("upload: timed out"))?
            .map_err(|e| anyhow!("upload: {e}"))?;
        tracing::info!(room = %room.room_id(), "post_log: posted");
        self.emit(json!({"ev": "log_posted", "room_id": room.room_id().as_str(), "event_id": sent.event_id.as_str()}));
        Ok(())
    }

    /// An address as its room ID, with the servers that know it added to
    /// `servers`; a room ID as it is. With few retries: the SDK's own
    /// lookup (in joining, previewing and knocking) retried a refusal
    /// without end (a server without federation answers 502), and the page
    /// said "Joining…" forever.
    pub(crate) async fn look_up_briefly(client: &Client, id: &RoomOrAliasId, servers: &mut Vec<OwnedServerName>) -> Result<OwnedRoomOrAliasId> {
        use matrix_sdk::ruma::api::client::alias::get_alias;
        let as_alias: Result<&RoomAliasId, &RoomId> = id.try_into();
        let Ok(alias) = as_alias else { return Ok(id.to_owned()) };
        let found = client
            .send(get_alias::v3::Request::new(alias.to_owned()))
            .with_request_config(matrix_sdk::config::RequestConfig::short_retry())
            .await
            .map_err(|e| anyhow!("{alias} could not be looked up from your server: {e}"))?;
        for s in found.servers {
            if !servers.contains(&s) {
                servers.push(s);
            }
        }
        Ok(found.room_id.into())
    }

    /// The direct chat with someone, made when there is none: "dm_ready".
    /// Not `encrypted`: an unencrypted direct chat with them, else a new
    /// one without encryption (the start dialog warns first); an
    /// encrypted chat is never handed out for it.
    pub(crate) async fn create_dm(&self, user_id: &str, encrypted: bool) -> Result<()> {
        let client = self.client().await?;
        let user = UserId::parse(user_id.trim())?;
        let room = if encrypted {
            match client.get_dm_room(&user) {
                Some(r) => r,
                None => client.create_dm(&user).await?,
            }
        } else {
            match client.get_dm_rooms(&user).find(|r| !r.encryption_state().is_encrypted()) {
                Some(r) => r,
                None => {
                    let mut req = create_room::v3::Request::new();
                    req.invite = vec![user.clone()];
                    req.is_direct = true;
                    req.preset = Some(create_room::v3::RoomPreset::TrustedPrivateChat);
                    tracing::info!("direct chat without encryption made");
                    client.create_room(req).await?
                }
            }
        };
        self.emit(json!({"ev": "dm_ready", "room_id": room.room_id().as_str(), "user_id": user.as_str()}));
        Ok(())
    }

    /// A new room or space, put into `parent` when given; answered by "joined".
    #[allow(clippy::too_many_arguments)]
    pub(crate) async fn create_room(
        &'static self,
        name: Option<&str>,
        topic: Option<&str>,
        public: bool,
        alias: Option<&str>,
        encrypted: Option<bool>,
        space: bool,
        parent: Option<&str>,
        join_rule: Option<&str>,
        federate: bool,
        call_room: bool,
    ) -> Result<()> {
        use matrix_sdk::ruma::events::room::join_rules::{AllowRule, JoinRule, Restricted, RoomJoinRulesEventContent};
        if space && call_room {
            bail!("a space cannot be a call room");
        }
        let client = self.client().await?;
        let mut req = create_room::v3::Request::new();
        req.name = name.map(str::to_owned);
        req.topic = topic.map(str::to_owned);
        req.preset = Some(if public { create_room::v3::RoomPreset::PublicChat } else { create_room::v3::RoomPreset::PrivateChat });
        if public {
            req.visibility = Visibility::Public;
            req.room_alias_name = alias.map(str::to_owned);
        }
        // a space holds no messages: nothing to encrypt
        if !space && encrypted.unwrap_or(!public) {
            let content = RoomEncryptionEventContent::with_recommended_defaults();
            req.initial_state.push(InitialStateEvent::with_empty_state_key(content).to_raw_any());
        }
        if let Some(content) = creation_content(space, call_room, federate) {
            req.creation_content = Some(matrix_sdk::ruma::serde::Raw::new(&content)?.cast_unchecked());
        }
        // who may join, when not public: invite (the preset's), ask to
        // join, or the members of the parent space
        // A rule that cannot be made is an error, not quietly "invite only"
        // (the audit found "knock_restricted" ignored and "restricted"
        // without a space turned into invite only)
        let space_rule = |knock: bool| -> Result<Option<JoinRule>> {
            let Some(p) = parent else { bail!("members of a space can join only a room in a space") };
            let allow = vec![AllowRule::room_membership(OwnedRoomId::try_from(p)?)];
            Ok(Some(if knock { JoinRule::KnockRestricted(Restricted::new(allow)) } else { JoinRule::Restricted(Restricted::new(allow)) }))
        };
        let rule = match join_rule {
            Some("knock") => Some(JoinRule::Knock),
            Some("restricted") => space_rule(false)?,
            Some("knock_restricted") => space_rule(true)?,
            Some("invite") | Some("public") | None => None,
            Some(other) => bail!("unknown join rule {other}"),
        };
        if let Some(rule) = rule {
            req.initial_state.push(InitialStateEvent::with_empty_state_key(RoomJoinRulesEventContent::new(rule)).to_raw_any());
        }
        // everyone may take part in calls (a call membership is a state
        // event); the map replaces the server's, so its defaults are
        // restated (Synapse's, as Element sends them)
        let mut events = json!({
            "m.room.name": POWER_MOD, "m.room.power_levels": POWER_ADMIN, "m.room.history_visibility": POWER_ADMIN,
            "m.room.canonical_alias": POWER_MOD, "m.room.avatar": POWER_MOD, "m.room.tombstone": POWER_ADMIN,
            "m.room.server_acl": POWER_ADMIN, "m.room.encryption": POWER_ADMIN,
        });
        for t in call::CALL_MEMBER_TYPES {
            events[t] = json!(0);
        }
        // a call room's call is its own: nobody but admins adds widgets
        // (Element's video rooms, createRoom.ts)
        if call_room {
            events[call::WIDGETS_TYPE] = json!(POWER_ADMIN);
        }
        // in a space only admins post (its rooms are its state)
        let mut levels = json!({ "events": events });
        if space {
            levels["events_default"] = json!(POWER_ADMIN);
        }
        req.power_level_content_override = Some(matrix_sdk::ruma::serde::Raw::new(&levels)?.cast_unchecked());
        // the new room's parent goes into its creation; the space's child
        // event after it. The SDK's add_child_to_space read the new room's
        // power levels and members, which no sync had brought yet, and
        // failed every time (0.9.3 tests)
        let own_server = client.user_id().map(|u| u.server_name().to_owned());
        let in_space = match parent {
            Some(p) => {
                let id = OwnedRoomId::try_from(p)?;
                let route = match client.get_room(&id) {
                    Some(s) => s.route().await.unwrap_or_default(),
                    None => Vec::new(),
                };
                req.initial_state.push(space_parent_state(&id, space_via(route, own_server.clone())));
                Some(id)
            }
            None => None,
        };
        let room = client.create_room(req).await?;
        if let Some(id) = in_space {
            let added = match client.get_room(&id) {
                Some(s) => s
                    .send_state_event_for_key(room.room_id(), SpaceChildEventContent::new(space_via(Vec::new(), own_server)))
                    .await
                    .map(|_| ())
                    .map_err(|e| anyhow!("{e}")),
                None => Err(anyhow!("the space is not known")),
            };
            if let Err(e) = added {
                tracing::info!(room = %room.room_id(), "space: adding the new room: {e}");
            } else if self.state.lock().await.space_lists.contains_key(id.as_str()) {
                // an open space page shows it (as space_add_child)
                self.space_open(id.as_str()).await.ok();
            }
        }
        self.emit(json!({"ev": "joined", "room_id": room.room_id().as_str(), "is_space": space}));
        Ok(())
    }

    /// Answered by "members".
    pub(crate) async fn room_members(&self, room_id: &str) -> Result<()> {
        let t = std::time::Instant::now();
        let room = self.room(room_id).await?;
        let all = room.members(RoomMemberships::ACTIVE | RoomMemberships::BAN).await?;
        // whom we verified, for the list's badge: crypto store reads, one a
        // member, so only up to the room trust's own limit
        let mut verified = std::collections::HashSet::new();
        if all.len() <= ROOM_TRUST_MAX_MEMBERS {
            let client = self.client().await?;
            for m in &all {
                if client.encryption().get_user_identity(m.user_id()).await.ok().flatten().is_some_and(|i| i.is_verified()) {
                    verified.insert(m.user_id().to_owned());
                }
            }
        }
        let members: Vec<Value> = all
            .iter()
            .map(|m| {
                let power = match m.power_level() {
                    UserPowerLevel::Infinite => Value::from("infinite"),
                    UserPowerLevel::Int(i) => Value::from(i64::from(i)),
                    _ => Value::Null,
                };
                // join, invite, knock or ban: the page sorts them in sections
                json!({"user_id": m.user_id().as_str(), "name": m.name(), "power": power,
                       "role": super::moderation::role_of(m.power_level()),
                       "membership": m.membership().to_string(),
                       // the members list's "Show picture" (avatar_full)
                       "has_avatar": m.avatar_url().is_some(),
                       "verified": verified.contains(m.user_id())})
            })
            .collect();
        tracing::debug!(target: "rustrx::perf", members = members.len(), ms = t.elapsed().as_millis() as u64, "room_members");
        self.emit(json!({"ev": "members", "room_id": room.room_id().as_str(), "members": members}));
        Ok(())
    }

    pub(crate) async fn set_room_name(&self, room_id: &str, name: String) -> Result<()> {
        let room = self.room(room_id).await?;
        room.set_name(name).await?;
        Ok(())
    }

    /// A picture file (the UI has turned it upright and scaled it down).
    pub(crate) async fn set_room_avatar(&self, room_id: &str, path: &str, w: Option<u64>, h: Option<u64>) -> Result<()> {
        let room = self.room(room_id).await?;
        let data = tokio::fs::read(path).await?;
        let mime = mime_guess::from_path(path).first_or(mime::IMAGE_JPEG);
        let mut info = matrix_sdk::ruma::events::room::avatar::ImageInfo::new();
        info.width = w.and_then(|n| UInt::try_from(n).ok());
        info.height = h.and_then(|n| UInt::try_from(n).ok());
        info.size = UInt::try_from(data.len() as u64).ok();
        info.mimetype = Some(mime.to_string());
        room.upload_avatar(&mime, data, Some(info)).await?;
        super::checks::remove_if_made_for_sending(std::path::Path::new(path)).await;
        // the room list fetches the new picture once the sync brings it
        Ok(())
    }

    pub(crate) async fn set_room_topic(&self, room_id: &str, topic: &str) -> Result<()> {
        let room = self.room(room_id).await?;
        room.set_room_topic(topic).await?;
        Ok(())
    }

    /// An invitation, with a reason or without. `check`: a person whose
    /// profile the server does not give (no such account, a typo, or a
    /// server that will not tell) is asked about first: "invite_unknown",
    /// and nobody is invited. A reason goes by the plain request, which
    /// hands over no keys: refused where the SDK's invite would share the
    /// earlier messages (history-share.js), so the invitation dialog's
    /// promise holds.
    pub(crate) async fn invite(&self, room_id: &str, user_id: &str, reason: Option<&str>, check: bool) -> Result<()> {
        use matrix_sdk::ruma::api::client::membership::invite_user::{self, v3::InviteUserId};
        let room = self.room(room_id).await?;
        let user = UserId::parse(user_id.trim())?;
        if check {
            if let Err(e) = room.client().account().fetch_user_profile_of(&user).await {
                tracing::info!("invite: no profile ({e}), asking first");
                self.emit(json!({"ev": "invite_unknown", "room_id": room.room_id().as_str(), "user_id": user.as_str(), "reason": reason}));
                return Ok(());
            }
        }
        let Some(reason) = reason else {
            room.invite_user_by_id(&user).await?;
            return Ok(());
        };
        if invite_shares_keys(room.encryption_state().is_encrypted(), &room.history_visibility_or_default()) {
            bail!("an invitation that hands over the earlier messages' keys takes no reason");
        }
        let mut recipient = InviteUserId::new(user);
        recipient.reason = Some(reason.to_owned());
        let request = invite_user::v3::Request::new(room.room_id().to_owned(), invite_user::v3::InvitationRecipient::UserId(recipient));
        room.client().send(request).await?;
        // as the SDK's invite: the members again before the next send
        room.mark_members_missing();
        Ok(())
    }

    /// The joined rooms this person is in too, as the store knows their
    /// members (a big room's are not all loaded: it may be missing):
    /// "shared_rooms", by name. None for oneself.
    pub(crate) async fn shared_rooms(&self, user_id: &str) -> Result<()> {
        use matrix_sdk::ruma::events::room::member::MembershipState;
        let client = self.client().await?;
        let user = UserId::parse(user_id.trim())?;
        let dir = self.data_dir.join(AVATAR_DIR);
        let mut rooms = Vec::new();
        if client.user_id() != Some(&*user) {
            for room in client.joined_rooms() {
                if !matches!(room.get_member_no_sync(&user).await, Ok(Some(m)) if *m.membership() == MembershipState::Join) {
                    continue;
                }
                let avatar = avatar_file(&dir, &room);
                rooms.push(json!({
                    "room_id": room.room_id().as_str(),
                    "name": room_name(&room),
                    "avatar_path": avatar.exists().then(|| avatar.to_string_lossy().into_owned()),
                    "is_dm": room.is_direct().await.unwrap_or(false),
                    "is_space": room.is_space(),
                }));
            }
        }
        let rooms = shared_rooms_shown(rooms);
        self.emit(json!({"ev": "shared_rooms", "user_id": user.as_str(), "rooms": rooms}));
        Ok(())
    }

    /// People from the user directory, rooms from the public directory of
    /// the own server; both are best effort. Answered by "search_results".
    pub(crate) async fn search(&self, term: &str) -> Result<()> {
        let client = self.client().await?;
        let mut req = get_public_rooms_filtered::v3::Request::new();
        req.limit = Some(SEARCH_ROOMS_LIMIT.into());
        req.filter.generic_search_term = Some(term.to_owned());
        let (users, rooms) = tokio::join!(client.search_users(term, SEARCH_USERS_LIMIT), client.public_rooms_filtered(req));
        let users: Vec<Value> = users
            .map(|r| r.results)
            .unwrap_or_else(|e| {
                tracing::info!("user search: {e}");
                Vec::new()
            })
            .into_iter()
            .filter(|u| Some(u.user_id.as_ref()) != client.user_id())
            .map(|u| json!({"user_id": u.user_id.as_str(), "name": u.display_name}))
            .collect();
        let rooms: Vec<Value> = rooms
            .map(|r| r.chunk)
            .unwrap_or_else(|e| {
                tracing::info!("room search: {e}");
                Vec::new()
            })
            .into_iter()
            .map(|r| {
                let joined = client.get_room(&r.room_id).is_some_and(|room| room.state() == RoomState::Joined);
                json!({
                    "room_id": r.room_id.as_str(),
                    "name": r.name,
                    "alias": r.canonical_alias.map(|a| a.to_string()),
                    "topic": r.topic,
                    "member_count": r.num_joined_members,
                    "joined": joined,
                })
            })
            .collect();
        self.emit(json!({"ev": "search_results", "term": term, "users": users, "rooms": rooms}));
        Ok(())
    }

    /// Rooms and spaces from one server's public directory (the own one
    /// without `server`), by part of their name, topic or address, for
    /// joining without the exact address. Answered by
    /// "room_search_results"; a server that will not answer gives none.
    pub(crate) async fn search_rooms(&self, term: &str, server: Option<&str>) -> Result<()> {
        let client = self.client().await?;
        let mut req = get_public_rooms_filtered::v3::Request::new();
        req.limit = Some(SEARCH_ROOMS_LIMIT.into());
        // no term: the directory's biggest rooms, to look through
        req.filter.generic_search_term = Some(term.trim()).filter(|t| !t.is_empty()).map(str::to_owned);
        // a name that is no server name is refused: searched on the own
        // server instead, its rooms would go out labelled with the typed one
        req.server = directory_server(server)?;
        let named = req.server.is_some();
        // spaces too: the directory leaves them out unless asked
        req.filter.room_types = vec![RoomTypeFilter::Default, RoomTypeFilter::Space];
        // a few retries, not the SDK's endless ones: a server that does not
        // share its directory answered 502 again and again, and the page
        // waited minutes for its note (seen on the C2, 0.9)
        let rooms: Vec<Value> = client
            .send(req)
            .with_request_config(matrix_sdk::config::RequestConfig::short_retry())
            .await
            .map(|r| r.chunk)
            .or_else(|e| {
                tracing::info!("room directory search: {e}");
                // another server's that failed is said (it may not share its
                // directory, or not be reached); the own one's reads as none
                if named { Err(anyhow!("directory of {} not searched: {e}", server.unwrap_or_default().trim())) } else { Ok(Vec::new()) }
            })?
            .into_iter()
            .map(|r| {
                let joined = client.get_room(&r.room_id).is_some_and(|room| room.state() == RoomState::Joined);
                json!({
                    "room_id": r.room_id.as_str(),
                    "name": r.name,
                    "alias": r.canonical_alias.map(|a| a.to_string()),
                    "topic": r.topic,
                    "member_count": r.num_joined_members,
                    "avatar_mxc": r.avatar_url.map(|u| u.to_string()),
                    "is_space": r.room_type == Some(RoomType::Space),
                    "joined": joined,
                })
            })
            .collect();
        self.emit(json!({"ev": "room_search_results", "term": term, "server": server, "rooms": rooms}));
        Ok(())
    }

    /// The whole room list once more, built anew: "rooms" (full), from the
    /// list task (rooms_resync), whose stream it is part of.
    pub(crate) async fn refresh_rooms(&self) -> Result<()> {
        self.client().await?;
        self.rooms_resync();
        Ok(())
    }

    /// The names some members have in a room, as its timeline names them
    /// (`member_name`: the display name, else the id's localpart), for the
    /// list of who reacted: "member_names". At most MEMBER_NAMES_MAX ids
    /// per ask; an id that does not parse is left out.
    pub(crate) async fn member_names(&self, room_id: &str, user_ids: &[String]) -> Result<()> {
        let room = self.room(room_id).await?;
        let mut names = serde_json::Map::new();
        for id in user_ids.iter().take(MEMBER_NAMES_MAX) {
            let Ok(user) = UserId::parse(id.as_str()) else { continue };
            names.insert(user.to_string(), json!(crate::serialize::member_name(&room, &user).await));
        }
        self.emit(json!({"ev": "member_names", "room_id": room.room_id().as_str(), "names": names}));
        Ok(())
    }

    /// One person, for their page: the name, whether we verified them,
    /// whether we ignore them, and in a room their power and what ours
    /// lets us do to them: "user_info".
    pub(crate) async fn user_info(&self, user_id: &str, room_id: Option<&str>) -> Result<()> {
        let client = self.client().await?;
        let user = UserId::parse(user_id.trim())?;
        let identity = client.encryption().get_user_identity(&user).await.ok().flatten();
        let ignored = client.subscribe_to_ignore_user_list_changes().get().iter().any(|u| u == user.as_str());
        let mut avatar: Option<String> = None;
        let mut info = json!({
            "ev": "user_info", "user_id": user.as_str(),
            "has_identity": identity.is_some(),
            "verified": identity.as_ref().map(|i| i.is_verified()).unwrap_or(false),
            "ignored": ignored,
            "is_self": client.user_id() == Some(&*user),
        });
        let power = |p: UserPowerLevel| match p {
            UserPowerLevel::Infinite => i64::MAX,
            UserPowerLevel::Int(i) => i64::from(i),
            _ => 0,
        };
        // their devices with each one's trust, and how their identity
        // stands: a change since it was first seen is known only in a room
        // whose page is open (the SDK's room stream, trust.rs)
        if client.user_id() != Some(&*user) {
            let (devices, _) = self.user_devices(&client, &user).await;
            info["devices"] = json!(devices);
            let warning = room_id
                .and_then(|r| RoomId::parse(r).ok())
                .and_then(|r| self.identity_warning(&r, &user));
            info["identity_state"] = json!(match (&identity, warning) {
                (_, Some(w)) => w,
                (Some(i), None) if i.has_verification_violation() => "verification_violation",
                (Some(i), None) if i.is_verified() => "verified",
                (Some(_), None) => "pinned",
                (None, None) => "",
            });
        }
        if let Some(room) = room_id.and_then(|r| RoomId::parse(r).ok()).and_then(|r| client.get_room(&r)) {
            info["room_id"] = json!(room.room_id().as_str());
            if let Ok(Some(member)) = room.get_member_no_sync(&user).await {
                // the levels as this device last set them, where the sync
                // has not brought that yet (moderation.rs): a changed role
                // shows at once
                let levels = self.effective_levels(&room).await.ok();
                let level_of = |u: &UserId, synced: UserPowerLevel| levels.as_ref().map_or(synced, |l| l.for_user(u));
                let theirs = level_of(&user, member.power_level());
                info["name"] = json!(member.name());
                avatar = member.avatar_url().map(|u| u.to_string());
                info["membership"] = json!(member.membership().to_string());
                info["power"] = json!(power(theirs));
                info["role"] = json!(super::moderation::role_of(theirs));
                if let Some(own) = client.user_id() {
                    if let Ok(Some(me)) = room.get_member_no_sync(own).await {
                        let mine = level_of(own, me.power_level());
                        // the server also wants our power above theirs
                        let above = power(mine) > power(theirs);
                        let (may_kick, may_ban) = match &levels {
                            Some(l) => (l.user_can_kick(own), l.user_can_ban(own)),
                            None => (me.can_kick(), me.can_ban()),
                        };
                        info["can_kick"] = json!(may_kick && above);
                        info["can_ban"] = json!(may_ban && above);
                        // their role from ours: only below our own level, and
                        // ourselves only downwards (it cannot be undone)
                        info["can_set_level"] = json!(levels.as_ref().is_some_and(|l| l.user_can_send_state(own, matrix_sdk::ruma::events::StateEventType::RoomPowerLevels))
                            && (above || client.user_id() == Some(&*user))
                            && !matches!(theirs, UserPowerLevel::Infinite));
                        info["own_level"] = json!(power(mine));
                        info["can_mute"] = json!(levels.as_ref().is_some_and(|l| l.user_can_send_state(own, matrix_sdk::ruma::events::StateEventType::RoomPowerLevels)) && above);
                        info["events_default"] = json!(levels.as_ref().map(|l| i64::from(l.events_default)));
                    }
                }
            }
        }
        // their profile: the name where no room gave it, and their time zone
        // (MSC4175, the stable name or the unstable one), for their local
        // time on their page
        let profile = client.account().fetch_user_profile_of(&user).await.ok();
        if info.get("name").is_none() {
            let field = |f: &str| profile.as_ref().and_then(|p| p.get(f).and_then(Value::as_str).map(str::to_owned));
            info["name"] = json!(field("displayname"));
            avatar = field("avatar_url");
        }
        if let Some(tz) = profile.as_ref().and_then(|p| time_zone_from(|k| p.get(k).cloned())) {
            info["time_zone"] = json!(tz);
        }
        // their picture as the room shows it (else their profile's), small;
        // avatar_full brings it large
        let avatar = avatar.filter(|u| u.starts_with("mxc://"));
        info["avatar_path"] = json!(match &avatar {
            Some(mxc) => self.member_avatar_file(&client, mxc).await,
            None => None,
        });
        self.emit(info);
        Ok(())
    }

    /// A person's picture large (their page's tap on it): as user_info
    /// takes it (the room's member event, else their profile), fetched at
    /// up to AVATAR_LARGE_PX, kept with the media (the cache's size limit
    /// and Clear media take it as any picture). Answered by "avatar_full" with the
    /// file, or an error where they have none or it is no picture.
    pub(crate) async fn avatar_full(&self, user_id: &str, room_id: Option<&str>) -> Result<()> {
        let client = self.client().await?;
        let user = UserId::parse(user_id.trim())?;
        let room = room_id.and_then(|r| RoomId::parse(r).ok()).and_then(|r| client.get_room(&r));
        let mut mxc = None;
        let mut member = false;
        if let Some(room) = &room {
            if let Ok(Some(m)) = room.get_member_no_sync(&user).await {
                member = true;
                mxc = m.avatar_url().map(|u| u.to_string());
            }
        }
        if !member {
            let profile = client.account().fetch_user_profile_of(&user).await?;
            mxc = profile.get("avatar_url").and_then(Value::as_str).map(str::to_owned);
        }
        let mxc = mxc.filter(|u| u.starts_with("mxc://")).context("no picture")?;
        let file = large_avatar_file(&self.data_dir.join(MEDIA_DIR), &mxc);
        if !file.exists() {
            let request = MediaRequestParameters {
                source: MediaSource::Plain(OwnedMxcUri::from(mxc.as_str())),
                format: MediaFormat::Thumbnail(MediaThumbnailSettings::new(AVATAR_LARGE_PX.into(), AVATAR_LARGE_PX.into())),
            };
            let bytes = client.media().get_media_content(&request, true).await?;
            // only a picture Rustrx draws is kept (audit UC2)
            crate::core::timeline::picture_extension(&bytes).context("the picture is in a format Rustrx does not show")?;
            crate::core::media_cache::write_whole(&file, &bytes, &crate::core::media_cache::temp_path(&file)).await?;
        } else {
            crate::core::media_cache::touch(&file);
        }
        self.emit(json!({"ev": "avatar_full", "user_id": user.as_str(), "path": file.to_string_lossy()}));
        Ok(())
    }

    /// Out of the room (kick), out and kept out (ban), or let back (unban);
    /// the room's member list and the person's page follow.
    pub(crate) async fn moderate(&self, action: &str, room_id: &str, user_id: &str, reason: Option<&str>) -> Result<()> {
        let room = self.room(room_id).await?;
        let user = UserId::parse(user_id.trim())?;
        match action {
            "kick" => room.kick_user(&user, reason).await?,
            "ban" => room.ban_user(&user, reason).await?,
            "unban" => room.unban_user(&user, reason).await?,
            other => bail!("no such action {other}"),
        }
        // the member's new state comes with the next sync: their info waits
        // for it a moment, or the person's page still offered Remove and Ban
        // after the ban (0.9.4 F19). Past MODERATE_SETTLE as it stands
        use matrix_sdk::ruma::events::room::member::MembershipState;
        let want = if action == "ban" { MembershipState::Ban } else { MembershipState::Leave };
        let deadline = std::time::Instant::now() + MODERATE_SETTLE;
        loop {
            let now = matches!(room.get_member_no_sync(&user).await, Ok(Some(m)) if *m.membership() == want);
            if now || std::time::Instant::now() >= deadline {
                if !now {
                    tracing::info!(action, "moderation: the member's new state not synced yet");
                }
                break;
            }
            tokio::time::sleep(MODERATE_POLL).await;
        }
        self.user_info(user_id, Some(room_id)).await
    }
}

/// A person's large picture (avatar_full) in the media folder, by its mxc
/// address as the small one (sender_avatar_file).
fn large_avatar_file(dir: &std::path::Path, mxc: &str) -> std::path::PathBuf {
    let hex: String = mxc.bytes().map(|b| format!("{b:02x}")).collect();
    dir.join(format!("avatar-{hex}.img"))
}

/// The server whose directory is searched: None for the own one (no name,
/// or a blank one), an error for a name that is not a server name.
fn directory_server(server: Option<&str>) -> Result<Option<OwnedServerName>> {
    match server.map(str::trim).filter(|s| !s.is_empty()) {
        None => Ok(None),
        Some(s) => OwnedServerName::try_from(s).map(Some).map_err(|_| anyhow!("not a server name: {s}")),
    }
}

/// A tag name as typed ("Work") as the m.tag key of one's own ("u.Work"):
/// trimmed, not empty, at most MAX_TAG_BYTES with its prefix (the spec's
/// limit). A name given with its prefix keeps it once.
/// A new room's m.room.create content beyond the server's own: a space's
/// type, and m.federate false for a room only the own server's people may
/// ever join (fixed for good). None when neither.
fn creation_content(space: bool, call_room: bool, federate: bool) -> Option<Value> {
    let mut c = serde_json::Map::new();
    if space {
        c.insert("type".into(), json!("m.space"));
    } else if call_room {
        c.insert("type".into(), json!(call::CALL_ROOM_TYPE));
    }
    if !federate {
        c.insert("m.federate".into(), json!(false));
    }
    (!c.is_empty()).then_some(Value::Object(c))
}

/// The shared rooms as the person's page lists them, by name: a space
/// named as one of the rooms is left out (a community's space and its
/// main room, "AsteroidOS" twice; the author, 12-07); the other spaces
/// stay, marked by their `is_space`.
fn shared_rooms_shown(mut rooms: Vec<Value>) -> Vec<Value> {
    let key = |r: &Value| r["name"].as_str().unwrap_or("").to_lowercase();
    let room_names: std::collections::HashSet<String> =
        rooms.iter().filter(|r| r["is_space"] != true).map(key).collect();
    rooms.retain(|r| r["is_space"] != true || !room_names.contains(&key(r)));
    rooms.sort_by_cached_key(key);
    rooms
}

/// Whether an invitation here hands over the keys of earlier messages:
/// the SDK shares them where the room is encrypted and its history is for
/// members (shared) or anyone (world_readable), as history-share.js says.
fn invite_shares_keys(encrypted: bool, visibility: &matrix_sdk::ruma::events::room::history_visibility::HistoryVisibility) -> bool {
    use matrix_sdk::ruma::events::room::history_visibility::HistoryVisibility;
    encrypted && matches!(visibility, HistoryVisibility::Shared | HistoryVisibility::WorldReadable)
}

fn user_tag(tag: &str) -> Result<UserTagName> {
    let t = tag.trim();
    let t = t.strip_prefix("u.").unwrap_or(t).trim();
    if t.is_empty() {
        bail!("a tag needs a name");
    }
    let full = format!("u.{t}");
    if full.len() > MAX_TAG_BYTES {
        bail!("a tag name is at most {} bytes", MAX_TAG_BYTES - 2);
    }
    UserTagName::from_str(&full).map_err(|e| anyhow!("{e}"))
}

/// The tags of one's own on a room as the row has them: the names without
/// "u.", sorted; the SDK's Favs and Low priority are is_fav and is_low.
pub(crate) fn user_tag_names(tags: &Tags) -> Vec<String> {
    let mut names: Vec<String> = tags
        .keys()
        .filter_map(|k| match k {
            TagName::User(u) => u.as_ref().strip_prefix("u.").filter(|n| !n.trim().is_empty()).map(str::to_owned),
            _ => None,
        })
        .collect();
    names.sort();
    names.dedup();
    names
}

/// The servers a space event names to reach a room: the room's route,
/// else our own server (a room just made has no members known yet, and a
/// child without a server counts as no child at all).
fn space_via(route: Vec<OwnedServerName>, own: Option<OwnedServerName>) -> Vec<OwnedServerName> {
    if route.is_empty() { own.into_iter().collect() } else { route }
}

/// A new room's m.space.parent, in its creation: canonical, as Element
/// makes a room in a space (createRoom.ts).
fn space_parent_state(space: &RoomId, via: Vec<OwnedServerName>) -> matrix_sdk::ruma::serde::Raw<matrix_sdk::ruma::events::AnyInitialStateEvent> {
    let mut content = SpaceParentEventContent::new(via);
    content.canonical = true;
    InitialStateEvent::new(space.to_owned(), content).to_raw_any()
}

#[cfg(test)]
mod tag_tests {
    use super::*;

    /// A room made in a space names the space as its parent from the
    /// start, and the servers are never empty. Planted-bugs: an empty via
    /// for a room without known members (the SDK's route of a new room),
    /// or the parent without the space's id as state key.
    #[test]
    fn a_new_room_in_a_space_has_its_parent_and_a_server() {
        let own: OwnedServerName = "tchncs.de".try_into().unwrap();
        let other: OwnedServerName = "matrix.org".try_into().unwrap();
        assert_eq!(space_via(Vec::new(), Some(own.clone())), vec![own.clone()]);
        assert_eq!(space_via(vec![other.clone()], Some(own.clone())), vec![other]);
        let space = OwnedRoomId::try_from("!space:tchncs.de").unwrap();
        let ev: Value = space_parent_state(&space, vec![own]).deserialize_as().unwrap();
        assert_eq!(ev["type"], "m.space.parent");
        assert_eq!(ev["state_key"], "!space:tchncs.de");
        assert_eq!(ev["content"]["via"], json!(["tchncs.de"]));
        assert_eq!(ev["content"]["canonical"], true);
    }

    /// Planted-bug: no strip_prefix in user_tag ("u.u.Work" on the wire,
    /// a second tag in Element), or the length checked without the prefix.
    #[test]
    fn tag_names_take_one_prefix() {
        assert_eq!(user_tag(" Work ").unwrap().as_ref(), "u.Work");
        assert_eq!(user_tag("u.Work").unwrap().as_ref(), "u.Work");
        assert!(user_tag("  ").is_err());
        assert!(user_tag("u. ").is_err());
        assert!(user_tag(&"x".repeat(MAX_TAG_BYTES - 2)).is_ok());
        assert!(user_tag(&"x".repeat(MAX_TAG_BYTES - 1)).is_err());
    }

    /// Only the u.* tags, without the prefix, sorted; m.favourite and a
    /// tag without a namespace stay out. Planted-bug: map every key.
    #[test]
    fn rows_list_user_tags_only() {
        let mut tags = Tags::new();
        for k in ["u.Work", "m.favourite", "m.lowpriority", "u.Family", "legacy", "u."] {
            tags.insert(TagName::from(k), TagInfo::new());
        }
        assert_eq!(user_tag_names(&tags), vec!["Family".to_owned(), "Work".to_owned()]);
    }
}

#[cfg(test)]
mod directory_tests {
    use super::directory_server;

    /// Planted-bug: `.ok()` on the parse (an invalid name searched the own
    /// server, and its rooms were labelled with the typed name).
    #[test]
    fn only_server_names_choose_a_directory() {
        assert_eq!(directory_server(None).unwrap(), None);
        assert_eq!(directory_server(Some("  ")).unwrap(), None);
        assert_eq!(directory_server(Some(" matrix.org ")).unwrap().unwrap().as_str(), "matrix.org");
        assert_eq!(directory_server(Some("tchncs.de:8448")).unwrap().unwrap().as_str(), "tchncs.de:8448");
        assert!(directory_server(Some("not a server")).is_err());
        assert!(directory_server(Some("https://matrix.org")).is_err());
    }
}

/// The switches of Settings > App > Notifications, by their wire names.
pub(crate) const PUSH_RULE_SWITCHES: &[&str] =
    &["room_mention", "invites", "calls", "user_mention", "display_name", "user_name", "bot_notices"];

/// A switch's rule: @room (the SDK reads and sets the old
/// .m.rule.roomnotif with it), an invitation to us, a classic call's
/// invite; a mention of us (the newer kind, with the message's m.mentions),
/// our display name or our user name in a message's text (the older
/// kinds, which some servers no longer have: null then), and a bot's
/// notice (m.notice), whose rule silences them (`switch_on`).
pub(crate) fn push_rule_of(name: &str) -> Option<(matrix_sdk::ruma::push::RuleKind, &'static str)> {
    use matrix_sdk::ruma::push::{PredefinedOverrideRuleId as O, PredefinedUnderrideRuleId as U, RuleKind};
    match name {
        "room_mention" => Some((RuleKind::Override, O::IsRoomMention.as_str())),
        "invites" => Some((RuleKind::Override, O::InviteForMe.as_str())),
        "calls" => Some((RuleKind::Underride, U::Call.as_str())),
        "user_mention" => Some((RuleKind::Override, O::IsUserMention.as_str())),
        // the older rules by their IDs: ruma marks them deprecated
        "display_name" => Some((RuleKind::Override, ".m.rule.contains_display_name")),
        "user_name" => Some((RuleKind::Content, ".m.rule.contains_user_name")),
        "bot_notices" => Some((RuleKind::Override, O::SuppressNotices.as_str())),
        _ => None,
    }
}

/// The kinds of push rules, in the order the server applies them.
pub(crate) const RULE_KINDS: &[&str] = &["override", "content", "room", "sender", "underride"];

/// Every rule of a ruleset (as ruma serializes it) in the order the server
/// applies them: its kind, id, whether it is the server's own and on, and
/// what it does (notify, with a sound, highlighted); a keyword rule's
/// pattern. Conditions stay out: the editor names rules, it does not
/// rewrite them.
pub(crate) fn ruleset_json(ruleset: &Value) -> Vec<Value> {
    let mut out = Vec::new();
    for kind in RULE_KINDS {
        for rule in ruleset.get(*kind).and_then(Value::as_array).into_iter().flatten() {
            let Some(id) = rule.get("rule_id").and_then(Value::as_str) else { continue };
            let actions = rule.get("actions").and_then(Value::as_array).cloned().unwrap_or_default();
            let tweak = |name: &str| {
                actions.iter().find(|a| a.get("set_tweak").and_then(Value::as_str) == Some(name))
            };
            let notify = actions.iter().any(|a| a.as_str() == Some("notify"));
            let sound = tweak("sound").is_some();
            // highlight with no value is true (the spec's default)
            let highlight = tweak("highlight").is_some_and(|t| t.get("value").and_then(Value::as_bool).unwrap_or(true));
            let mut r = json!({
                "kind": kind,
                "rule_id": id,
                "default": rule.get("default").and_then(Value::as_bool).unwrap_or(false),
                "enabled": rule.get("enabled").and_then(Value::as_bool).unwrap_or(false),
                "notify": notify,
                "sound": notify && sound,
                "highlight": notify && highlight,
            });
            if let Some(p) = rule.get("pattern").and_then(Value::as_str) {
                r["pattern"] = json!(p);
            }
            out.push(r);
        }
    }
    out
}

/// Whether the rule of this kind and id is on; none when the ruleset has
/// no such rule.
pub(crate) fn rule_enabled(rules: &[Value], kind: &str, id: &str) -> Option<bool> {
    rules
        .iter()
        .find(|r| r.get("kind").and_then(Value::as_str) == Some(kind) && r.get("rule_id").and_then(Value::as_str) == Some(id))
        .and_then(|r| r.get("enabled").and_then(Value::as_bool))
}

/// A switch's state from its rule's, and the rule's from the switch: the
/// same, except for bot notices, whose rule is on while they are silent.
pub(crate) fn switch_on(name: &str, enabled: bool) -> bool {
    if name == "bot_notices" { !enabled } else { enabled }
}

/// A profile's time zone (MSC4175): "m.tz", else the unstable
/// "us.cloke.msc4175.tz" older clients write; an IANA name, checked for
/// its shape only (the UI shows nothing for one the phone does not know).
#[cfg(test)]
pub(crate) fn time_zone_of(profile: &Value) -> Option<String> {
    time_zone_from(|k| profile.get(k).cloned())
}

/// The same from a profile response's fields (`get_profile`'s `get`).
pub(crate) fn time_zone_from(get: impl Fn(&str) -> Option<Value>) -> Option<String> {
    ["m.tz", TZ_UNSTABLE]
        .iter()
        .filter_map(|k| get(k))
        .filter_map(|v| v.as_str().map(str::to_owned))
        .collect::<Vec<_>>()
        .into_iter()
        .map(|t| t.trim().to_owned())
        .find(|t| time_zone_ok(t))
}

/// The unstable profile field of MSC4175, written beside the stable one.
pub(crate) const TZ_UNSTABLE: &str = "us.cloke.msc4175.tz";

/// "Europe/Berlin", "UTC", "America/Argentina/Buenos_Aires": letters,
/// digits, "/", "_", "-", "+", at most 64.
pub(crate) fn time_zone_ok(tz: &str) -> bool {
    !tz.is_empty() && tz.len() <= 64 && tz.chars().all(|c| c.is_ascii_alphanumeric() || "/_-+".contains(c))
}

/// A keyword as typed, without the spaces around it; none when empty.
pub(crate) fn keyword_of(typed: &str) -> Option<String> {
    let k = typed.trim();
    (!k.is_empty()).then(|| k.to_owned())
}

/// A declined invitation is no room one left (0.9.4 F23, the author's
/// D12): our last member event is a leave by ourselves whose previous
/// membership was the invitation. Everything else stays listed: a room
/// with no member event of ours stored, a request to join withdrawn or
/// refused, an invitation its sender took back.
pub(crate) fn declined_invite(member: &Value, own: &str) -> bool {
    member.pointer("/content/membership").and_then(Value::as_str) == Some("leave")
        && member.get("sender").and_then(Value::as_str) == Some(own)
        && member.pointer("/unsigned/prev_content/membership").and_then(Value::as_str) == Some("invite")
}

/// The declined invitations noted by this login (room ids), for
/// left_rooms when the store keeps no member event of ours for them
pub(crate) const DECLINED_FILE: &str = "declined-invites.json";
/// a note larger than this is not read (joined, listed and forgotten rooms
/// leave it)
const DECLINED_MAX: u64 = 256 * 1024;

pub(crate) fn declined_load(path: &std::path::Path) -> HashSet<String> {
    crate::core::json_file_read(path, DECLINED_MAX)
}

/// Changes the noted declined invitations; the file goes when none is
/// left. Read and written under one lock, as the commands run at once.
pub(crate) fn declined_change(path: &std::path::Path, change: impl FnOnce(&mut HashSet<String>)) {
    static LOCK: std::sync::Mutex<()> = std::sync::Mutex::new(());
    let _held = LOCK.lock();
    let mut declined = declined_load(path);
    change(&mut declined);
    if declined.is_empty() {
        std::fs::remove_file(path).ok();
        return;
    }
    if !crate::core::json_file_write(path, &declined) {
        tracing::info!("left rooms: declined invitations not saved");
    }
}

/// A noted declined invitation stays hidden while our member event is
/// missing, still the invitation (what the store holds after a restart:
/// 9417 test on the C2) or our own leave; any other (a kick or ban after a
/// later join, a leave after joining) lists it again.
pub(crate) fn still_noted(member: &Value, own: &str) -> bool {
    if member.is_null() || member.pointer("/content/membership").and_then(Value::as_str) == Some("invite") {
        return true;
    }
    member.pointer("/content/membership").and_then(Value::as_str) == Some("leave")
        && member.get("sender").and_then(Value::as_str) == Some(own)
        && member.pointer("/unsigned/prev_content/membership").and_then(Value::as_str) != Some("join")
}

/// A left room's row from the own member event (Null: none stored):
/// when it was left (`left_ts`, ms; absent when unknown), and whether
/// someone else removed us (`removed`) or banned us (`banned`).
pub(crate) fn left_room_json(member: &Value, own: &str) -> Value {
    let membership = member.pointer("/content/membership").and_then(Value::as_str).unwrap_or("");
    let gone = membership == "leave" || membership == "ban";
    let mut row = json!({
        "banned": membership == "ban",
        "removed": gone && member.get("sender").and_then(Value::as_str).is_some_and(|s| s != own),
    });
    if let Some(ts) = member.get("origin_server_ts").and_then(Value::as_u64).filter(|_| gone) {
        row["left_ts"] = json!(ts);
    }
    row
}

/// The own member event's content in a room, as the store has it.
async fn own_member_content(room: &Room) -> Result<Value> {
    use matrix_sdk::deserialized_responses::RawAnySyncOrStrippedState;
    use matrix_sdk::ruma::events::StateEventType;
    let raw = room
        .get_state_event(StateEventType::RoomMember, room.own_user_id().as_str())
        .await?
        .context("no membership of ours in this room")?;
    let event: Value = match raw {
        RawAnySyncOrStrippedState::Sync(r) => r.deserialize_as()?,
        RawAnySyncOrStrippedState::Stripped(r) => r.deserialize_as()?,
    };
    Ok(event.get("content").cloned().unwrap_or_else(|| json!({})))
}

/// The own member event's content with one field set (None: removed):
/// still a join, the rest as it was (fields other clients set stay), but
/// the restricted join's authorisation and a reason, which belonged to the
/// join itself (nheko's /roomnick sends the name, picture and membership
/// alone).
fn member_content_with(current: &Value, field: &str, value: Option<&str>) -> Value {
    let mut c = current.as_object().cloned().unwrap_or_default();
    c.insert("membership".to_owned(), json!("join"));
    c.remove("join_authorised_via_users_server");
    c.remove("reason");
    match value {
        Some(v) => c.insert(field.to_owned(), json!(v)),
        None => c.remove(field),
    };
    Value::Object(c)
}

#[cfg(test)]
mod tests {
    use super::*;

    /// A space's type and the no-federation flag, each only when asked.
    /// Planted-bug: write m.federate true for every room, or drop the
    /// space type when federate is off.
    #[test]
    fn creation_content_only_what_was_asked() {
        assert_eq!(creation_content(false, false, true), None);
        assert_eq!(creation_content(true, false, true), Some(json!({"type": "m.space"})));
        assert_eq!(creation_content(false, false, false), Some(json!({"m.federate": false})));
        assert_eq!(creation_content(true, false, false), Some(json!({"type": "m.space", "m.federate": false})));
        // a call room, Element's video room (MSC3417); the type the SDK reads back
        assert_eq!(creation_content(false, true, true), Some(json!({"type": "org.matrix.msc3417.call"})));
        assert_eq!(creation_content(false, true, false), Some(json!({"type": "org.matrix.msc3417.call", "m.federate": false})));
        assert_eq!(
            matrix_sdk::ruma::room::RoomType::from(call::CALL_ROOM_TYPE),
            matrix_sdk::ruma::room::RoomType::Call
        );
    }

    /// A space named as a shared room goes (any case); a space of its own
    /// name stays; by name after.
    /// Planted-bugs: drop every space, or compare names with their case.
    #[test]
    fn a_space_named_as_a_room_goes() {
        let rows = vec![
            json!({"room_id": "!s", "name": "asteroidOS", "is_space": true}),
            json!({"room_id": "!r", "name": "AsteroidOS", "is_space": false}),
            json!({"room_id": "!t", "name": "Tools", "is_space": true}),
            json!({"room_id": "!a", "name": "alpha", "is_space": false}),
        ];
        let shown = shared_rooms_shown(rows);
        let got: Vec<&str> = shown.iter().map(|r| r["room_id"].as_str().unwrap()).collect();
        assert_eq!(got, vec!["!a", "!r", "!t"]);
    }

    /// A reason goes only where the invitation shares no keys: encrypted
    /// with the history for members or anyone is the SDK's key sharing.
    /// Planted-bug: drop `encrypted &&`, or leave out WorldReadable.
    #[test]
    fn a_reason_only_where_no_keys_go() {
        use matrix_sdk::ruma::events::room::history_visibility::HistoryVisibility as H;
        assert!(invite_shares_keys(true, &H::Shared));
        assert!(invite_shares_keys(true, &H::WorldReadable));
        assert!(!invite_shares_keys(true, &H::Invited));
        assert!(!invite_shares_keys(true, &H::Joined));
        assert!(!invite_shares_keys(false, &H::Shared));
        assert!(!invite_shares_keys(false, &H::WorldReadable));
    }

    /// A leave's own time and who did it; a join (a store not caught up)
    /// gives no time.
    /// Planted-bug: take `origin_server_ts` whatever the membership, or
    /// call our own leave a removal.
    #[test]
    fn a_left_room_says_when_and_how() {
        let own = "@me:x";
        let leave = json!({"sender": own, "origin_server_ts": 1700, "content": {"membership": "leave"}});
        assert_eq!(left_room_json(&leave, own), json!({"banned": false, "removed": false, "left_ts": 1700}));
        let kick = json!({"sender": "@mod:x", "origin_server_ts": 1800, "content": {"membership": "leave"}});
        assert_eq!(left_room_json(&kick, own), json!({"banned": false, "removed": true, "left_ts": 1800}));
        let ban = json!({"sender": "@mod:x", "origin_server_ts": 1900, "content": {"membership": "ban"}});
        assert_eq!(left_room_json(&ban, own), json!({"banned": true, "removed": true, "left_ts": 1900}));
        let join = json!({"sender": own, "origin_server_ts": 1600, "content": {"membership": "join"}});
        assert_eq!(left_room_json(&join, own), json!({"banned": false, "removed": false}));
        assert_eq!(left_room_json(&Value::Null, own), json!({"banned": false, "removed": false}));
    }

    /// Only an invitation we declined ourselves stays out of Left rooms;
    /// a room left after joining, a kick, no member event, a withdrawn or
    /// refused request to join and an invitation taken back stay in.
    /// Planted-bug: drop the sender check (an invitation taken back goes),
    /// or hide rooms with no member event.
    #[test]
    fn a_noted_declined_invitation_stays_hidden() {
        let own = "@me:x";
        // nothing stored after a restart: hidden by the note
        assert!(still_noted(&Value::Null, own));
        // the invitation itself, what the store holds after a restart
        assert!(still_noted(&json!({"sender": "@them:x", "content": {"membership": "invite"}}), own));
        // our own leave, its previous state unknown: still hidden
        assert!(still_noted(&json!({"sender": own, "content": {"membership": "leave"}}), own));
        // joined later and left: listed
        let left = json!({"sender": own, "content": {"membership": "leave"},
                          "unsigned": {"prev_content": {"membership": "join"}}});
        assert!(!still_noted(&left, own));
        // removed or banned by someone else: listed
        assert!(!still_noted(&json!({"sender": "@mod:x", "content": {"membership": "leave"}}), own));
        assert!(!still_noted(&json!({"sender": "@mod:x", "content": {"membership": "ban"}}), own));
    }

    #[test]
    fn a_declined_invitation_is_no_left_room() {
        let own = "@me:x";
        let leave = |sender: &str, prev: &str| {
            json!({"sender": sender, "content": {"membership": "leave"},
                   "unsigned": {"prev_content": {"membership": prev}}})
        };
        assert!(declined_invite(&leave(own, "invite"), own));
        // kept: no member event stored
        assert!(!declined_invite(&Value::Null, own));
        // kept: an invitation its sender took back
        assert!(!declined_invite(&leave("@them:x", "invite"), own));
        // kept: a request to join withdrawn, or refused by a moderator
        assert!(!declined_invite(&leave(own, "knock"), own));
        assert!(!declined_invite(&leave("@mod:x", "knock"), own));
        // kept: left after joining, removed, a leave without its previous state
        assert!(!declined_invite(&leave(own, "join"), own));
        assert!(!declined_invite(&leave("@mod:x", "join"), own));
        assert!(!declined_invite(&json!({"sender": own, "content": {"membership": "leave"}}), own));
        // kept: a stale join, a ban after the invitation
        assert!(!declined_invite(&json!({"sender": own, "content": {"membership": "join"}}), own));
        let ban = json!({"sender": "@mod:x", "content": {"membership": "ban"},
                         "unsigned": {"prev_content": {"membership": "invite"}}});
        assert!(!declined_invite(&ban, own));
    }

    /// A name for one room changes that field only, and stays a join.
    /// Planted-bug: keep `join_authorised_via_users_server` (a restricted
    /// room's server refuses a join signed for someone else's), or start
    /// from an empty content (the picture went with a new name).
    #[test]
    fn a_room_name_keeps_the_rest_of_the_membership() {
        let current = json!({"membership": "join", "displayname": "Timo", "avatar_url": "mxc://a/b",
                             "join_authorised_via_users_server": "@mod:a", "reason": "hi", "is_direct": true});
        let c = member_content_with(&current, "displayname", Some("Timo (work)"));
        assert_eq!(c, json!({"membership": "join", "displayname": "Timo (work)", "avatar_url": "mxc://a/b", "is_direct": true}));
        let c = member_content_with(&current, "avatar_url", None);
        assert_eq!(c, json!({"membership": "join", "displayname": "Timo", "is_direct": true}));
        // a content that is not one (a broken event) still makes a join
        assert_eq!(member_content_with(&Value::Null, "displayname", Some("T")), json!({"membership": "join", "displayname": "T"}));
        assert_eq!(member_content_with(&json!({"membership": "invite"}), "displayname", Some("T"))["membership"], "join");
    }

    /// Each switch is the rule other clients show under the same name.
    /// Planted-bug: "calls" as an override rule, or "invites" as the
    /// member-event rule (.m.rule.member_event) that mutes joins.
    #[test]
    fn switches_are_the_spec_rules() {
        use matrix_sdk::ruma::push::RuleKind;
        assert_eq!(push_rule_of("room_mention"), Some((RuleKind::Override, ".m.rule.is_room_mention")));
        assert_eq!(push_rule_of("invites"), Some((RuleKind::Override, ".m.rule.invite_for_me")));
        assert_eq!(push_rule_of("calls"), Some((RuleKind::Underride, ".m.rule.call")));
        assert_eq!(push_rule_of("user_mention"), Some((RuleKind::Override, ".m.rule.is_user_mention")));
        assert_eq!(push_rule_of("display_name"), Some((RuleKind::Override, ".m.rule.contains_display_name")));
        assert_eq!(push_rule_of("user_name"), Some((RuleKind::Content, ".m.rule.contains_user_name")));
        assert_eq!(push_rule_of("bot_notices"), Some((RuleKind::Override, ".m.rule.suppress_notices")));
        assert_eq!(push_rule_of("master"), None);
        assert!(PUSH_RULE_SWITCHES.iter().all(|s| push_rule_of(s).is_some()));
    }

    /// The bot notices' rule silences them: its switch is the rule turned
    /// round, both ways; every other switch is its rule.
    /// Planted-bug: no inversion (the switch "on" silences the bots), or
    /// inverting every rule.
    #[test]
    fn the_bot_switch_is_its_rule_turned_round() {
        assert!(!switch_on("bot_notices", true));
        assert!(switch_on("bot_notices", false));
        for name in PUSH_RULE_SWITCHES.iter().filter(|n| **n != "bot_notices") {
            assert!(switch_on(name, true), "{name}");
            assert!(!switch_on(name, false), "{name}");
        }
    }

    /// The stable field first, the unstable one where it is missing, and
    /// nothing that is no zone name.
    /// Planted-bug: the unstable field preferred, or no shape check (a
    /// profile could put any text on the page).
    #[test]
    fn time_zone_from_either_field() {
        assert_eq!(time_zone_of(&json!({"m.tz": "Europe/Berlin", TZ_UNSTABLE: "Asia/Tokyo"})), Some("Europe/Berlin".to_owned()));
        assert_eq!(time_zone_of(&json!({TZ_UNSTABLE: "Asia/Tokyo"})), Some("Asia/Tokyo".to_owned()));
        assert_eq!(time_zone_of(&json!({"m.tz": "<b>x</b>", TZ_UNSTABLE: "UTC"})), Some("UTC".to_owned()));
        assert_eq!(time_zone_of(&json!({"m.tz": 5})), None);
        assert_eq!(time_zone_of(&json!({})), None);
        assert!(time_zone_ok("America/Argentina/Buenos_Aires"));
        assert!(!time_zone_ok(""));
        assert!(!time_zone_ok("a b"));
    }

    /// Planted-bug: a keyword of spaces becomes a rule matching nothing
    /// (or everything, as a glob of whitespace).
    #[test]
    fn keywords_are_trimmed_and_never_empty() {
        assert_eq!(keyword_of("  Rustrx "), Some("Rustrx".to_owned()));
        assert_eq!(keyword_of(" \t "), None);
        assert_eq!(keyword_of(""), None);
    }

    /// The ruleset as the editor lists it: every kind in the server's
    /// order, the actions read (highlight without a value is on, a rule
    /// that does not notify has no sound), a keyword's pattern; the
    /// switches read from the same list.
    /// Planted-bugs: list the kinds in another order; take a bare
    /// highlight tweak as off; drop the pattern.
    #[test]
    fn ruleset_for_the_editor() {
        let set = json!({
            "underride": [{"rule_id": ".m.rule.call", "default": true, "enabled": true, "actions": ["notify", {"set_tweak": "sound", "value": "ring"}]}],
            "override": [
                {"rule_id": ".m.rule.master", "default": true, "enabled": false, "actions": []},
                {"rule_id": ".m.rule.is_room_mention", "default": true, "enabled": true, "actions": ["notify", {"set_tweak": "highlight"}]}
            ],
            "content": [{"rule_id": "rustrx", "default": false, "enabled": true, "pattern": "rustrx", "actions": ["notify", {"set_tweak": "highlight", "value": false}]}],
            "room": [{"rule_id": "!r:x", "default": false, "enabled": true, "actions": []}],
            "sender": []
        });
        let rules = ruleset_json(&set);
        let ids: Vec<&str> = rules.iter().map(|r| r["rule_id"].as_str().unwrap()).collect();
        assert_eq!(ids, vec![".m.rule.master", ".m.rule.is_room_mention", "rustrx", "!r:x", ".m.rule.call"]);
        assert_eq!(rules[1]["highlight"], json!(true));
        assert_eq!(rules[2]["highlight"], json!(false));
        assert_eq!(rules[2]["pattern"], json!("rustrx"));
        assert_eq!(rules[3]["notify"], json!(false));
        assert_eq!(rules[4]["sound"], json!(true));
        assert_eq!(rule_enabled(&rules, "override", ".m.rule.master"), Some(false));
        assert_eq!(rule_enabled(&rules, "underride", ".m.rule.call"), Some(true));
        assert_eq!(rule_enabled(&rules, "override", ".m.rule.call"), None);
    }
}

/// A room's notification choice as the SDK's mode and the kind of the rule
/// it writes under the room's id (set_room_notification_mode: a Room rule
/// for all and mentions, an Override rule for mute); None: the account's.
pub(crate) fn room_mode_of(mode: &str) -> Option<(RoomNotificationMode, matrix_sdk::ruma::push::RuleKind)> {
    use matrix_sdk::ruma::push::RuleKind;
    match mode {
        "all" => Some((RoomNotificationMode::AllMessages, RuleKind::Room)),
        "mentions" => Some((RoomNotificationMode::MentionsAndKeywordsOnly, RuleKind::Room)),
        "mute" => Some((RoomNotificationMode::Mute, RuleKind::Override)),
        _ => None,
    }
}

#[cfg(test)]
mod room_mode_tests {
    use super::room_mode_of;
    use matrix_sdk::notification_settings::RoomNotificationMode;
    use matrix_sdk::ruma::push::RuleKind;

    // the rule switched on after the write is the kind the SDK writes for
    // that mode (a Room rule for all and mentions, an Override for mute),
    // so a rule switched off before comes back on (Cahoots, 2026-12-21).
    // Planted-bug: mute as a Room rule.
    #[test]
    fn each_mode_switches_on_the_rule_it_writes() {
        assert_eq!(room_mode_of("all"), Some((RoomNotificationMode::AllMessages, RuleKind::Room)));
        assert_eq!(room_mode_of("mentions"), Some((RoomNotificationMode::MentionsAndKeywordsOnly, RuleKind::Room)));
        assert_eq!(room_mode_of("mute"), Some((RoomNotificationMode::Mute, RuleKind::Override)));
        assert_eq!(room_mode_of("default"), None);
        assert_eq!(room_mode_of(""), None);
    }
}
