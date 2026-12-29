// SPDX-License-Identifier: GPL-3.0-or-later
//! Commands from the UI: parsing and dispatch. Each command is one call
//! into the file of its domain; the arms follow protocol.rs's sections.
//! (part of `impl Core`, split out of core.rs; the items it uses live there)

use super::*;

impl Core {
    pub(crate) fn dispatch(&'static self, v: Value) {
        let cmd = v.get("cmd").and_then(Value::as_str).unwrap_or("").to_owned();
        let room = v.get("room_id").and_then(Value::as_str).unwrap_or("").to_owned();
        // the UI logs each command it sends (Rustrx::commandTo), the frequent
        // ones only when they fail: here only with RUSTRX_LOG
        tracing::debug!(%cmd, %room, "command");
        // the shape is checked before anything runs (protocol.rs)
        let command: Command = match crate::protocol::parse(v) {
            Ok(c) => c,
            Err(e) => {
                self.error(&cmd, &anyhow!("{e}"));
                return;
            }
        };
        // checked under the list's lock, which shutdown takes to set it:
        // no command slips in after the list was emptied
        let Ok(mut running) = self.commands.lock() else { return };
        if self.stopped.load(std::sync::atomic::Ordering::Acquire) {
            tracing::info!(%cmd, "command after shutdown, not run");
            return;
        }
        running.retain(|t| !t.is_finished());
        running.push(self.rt.spawn(async move {
            // a panic in a handler would end its task silently, and the UI
            // would wait for an answer that never comes
            match std::panic::AssertUnwindSafe(self.handle(command)).catch_unwind().await {
                Ok(Ok(())) => {}
                Ok(Err(e)) => self.error(&cmd, &e),
                Err(_) => self.error(&cmd, &anyhow!("internal error")),
            }
        }));
    }

    #[cfg(test)]
    pub(crate) fn is_stopped(&self) -> bool {
        self.stopped.load(std::sync::atomic::Ordering::Acquire)
    }

    /// The running commands, taken out for the shutdown to abort; none
    /// when the core was stopped already (a second shutdown).
    pub(crate) fn take_commands(&self) -> Option<Vec<JoinHandle<()>>> {
        let mut running = self.commands.lock().unwrap_or_else(|e| e.into_inner());
        if self.stopped.swap(true, std::sync::atomic::Ordering::AcqRel) {
            return None;
        }
        Some(std::mem::take(&mut *running))
    }

    pub(crate) async fn handle(&'static self, command: Command) -> Result<()> {
        use Command::*;
        // restricted mode: no message into a room where someone's changed
        // identity is not accepted yet (trust.rs; the reply from a
        // notification holds itself, as a failed reply kept as draft)
        if let Some(room) = message_room(&command) {
            self.refuse_held_send(room).await?;
        }
        match command {
            // --- session (session.rs) ---
            ProbeServer { user, homeserver } => self.probe_server(user, homeserver).await,
            LoginPassword { user, password, homeserver } => self.login_password(user, password, homeserver).await,
            LoginSso { user, homeserver, idp, done_page } => self.login_sso(user, homeserver, idp, done_page).await,
            LoginOauth { user, homeserver, signup, done_page } => self.login_oauth(user, homeserver, signup.unwrap_or(false), done_page).await,
            LoginQr { user, homeserver } => self.login_qr(user, homeserver).await,
            QrCheckCode { code } => self.qr_check_code(code).await,
            QrScanned { data } => self.qr_scanned(&data).await,
            GrantQr => self.grant_qr().await,
            LoginCancel => {
                self.login_cancel();
                Ok(())
            }
            // --- a new account, a forgotten password (register.rs) ---
            RegisterStart { homeserver, username, password } => self.register_start(homeserver, username, password).await,
            RegisterContinue { token, accept } => self.register_continue(token, accept.unwrap_or(false)).await,
            RegisterCancel => {
                self.register_cancel().await;
                Ok(())
            }
            PasswordResetStart { user, homeserver, email } => self.password_reset_start(user, homeserver, email).await,
            PasswordReset { password, logout_devices } => self.password_reset(password, logout_devices.unwrap_or(true)).await,
            Restore => {
                if self.state.lock().await.client.is_none() {
                    self.boot();
                }
                Ok(())
            }
            SetClassicSync { classic } => self.set_classic_sync(classic).await,
            SetRestrictedMode { on } => self.set_restricted_mode(on).await,
            SyncPause => self.sync_pause().await,
            SyncResume => self.sync_resume().await,
            Logout => self.logout().await,

            // --- the open room (timeline.rs, threads.rs, push.rs, packs.rs) ---
            OpenRoom { room_id, hide_changes, hide, at_event } => {
                let hidden = super::timeline::hidden_mask(hide_changes.unwrap_or(false), hide.as_deref().unwrap_or(&[]));
                self.open_room(&room_id, hidden, given(&at_event)).await
            }
            CloseRoom => {
                self.close_room().await;
                Ok(())
            }
            PaginateBack { room_id, count } => self.paginate_back(&room_id, count).await,
            PaginateForward { room_id, count } => self.paginate_forward(&room_id, count).await,
            EventAtTime { room_id, ts } => self.event_at_time(&room_id, ts).await,
            SearchBack { room_id, until, ask } => self.search_back(&room_id, until, ask).await,
            SearchBackStop { ask } => {
                self.search_back_stop(ask);
                Ok(())
            }
            TimelineResync { room_id, thread_root } => self.timeline_resync(&room_id, given(&thread_root)).await,
            SendText { room_id, body, reply_to, markdown, emotes, thread_root, emote, mentions, rooms, effect, notice } => {
                match given(&effect) {
                    Some(effect) => self.send_effect(&room_id, &body, effect, given(&reply_to)).await,
                    None => {
                        let kind = TextKind::of(emote.unwrap_or(false), notice.unwrap_or(false));
                        self.send_text(&room_id, &body, given(&reply_to), markdown.unwrap_or(true), emotes.as_ref(),
                                       given(&thread_root), kind, mentions.as_deref().unwrap_or(&[]),
                                       rooms.as_deref().unwrap_or(&[]))
                            .await
                    }
                }
            }
            NotificationReply { room_id, body } => {
                self.notification_reply(&room_id, &body).await;
                Ok(())
            }
            SendSticker { room_id, mxc, body, info, thread_root } => {
                self.send_sticker(&room_id, &mxc, &body, info, given(&thread_root)).await
            }
            SendLocation { room_id, latitude, longitude, accuracy, body, thread_root } => {
                self.send_location(&room_id, latitude, longitude, accuracy, &body, given(&thread_root)).await
            }
            LiveLocationStart { room_id, duration_ms } => self.live_location_start(&room_id, duration_ms).await,
            LiveLocationBeacon { room_id, latitude, longitude, accuracy, fixed_at } => {
                self.live_location_beacon(&room_id, latitude, longitude, accuracy, fixed_at).await
            }
            LiveLocationStop { room_id } => self.live_location_end(&room_id, "stopped").await,
            OpenThread { room_id, thread_root } => self.open_thread(&room_id, &thread_root).await,
            SaveDraft { room_id, text, thread_root } => self.save_draft(&room_id, &text, thread_root.as_deref()).await,
            RetrySend { room_id, txn_id } => self.retry_send(&room_id, &txn_id).await,
            CloseThread => {
                self.close_thread().await;
                Ok(())
            }
            ThreadList { room_id } => self.thread_list(&room_id).await,
            CloseThreadList => {
                self.close_thread_list().await;
                Ok(())
            }
            MarkThreadRead { private } => self.mark_thread_read(private.unwrap_or(false)).await,
            OpenMedia { room_id } => self.open_media(&room_id).await,
            MediaMore { room_id } => self.media_more(&room_id).await,
            CloseMedia => {
                self.close_media().await;
                Ok(())
            }
            OpenPolls { room_id } => self.open_polls(&room_id).await,
            PollsMore { room_id } => self.polls_more(&room_id).await,
            ClosePolls => {
                self.close_polls().await;
                Ok(())
            }
            PushSet { endpoint, gateway, old, lang } => self.push_set(&endpoint, &gateway, given(&old), given(&lang)).await,
            PushRemove { endpoint } => self.push_remove(&endpoint).await,
            PushCheck { endpoint } => self.push_check(&endpoint).await,
            PushHandle { room_id, event_id } => self.push_handle(&room_id, &event_id).await,
            SendFile { room_id, path, mime, caption, w, h, thumb_path, thumb_w, thumb_h, blurhash, voice, duration_ms, thread_root, spoiler, reply_to, gallery, gallery_index } => {
                let voice = voice.unwrap_or(false);
                let blurhash = blurhash.filter(|b| crate::serialize::blurhash_ok(b));
                self.send_file(&room_id, path, given(&mime), given(&caption), w, h, thumb_path, thumb_w, thumb_h, blurhash, voice, duration_ms, given(&thread_root), spoiler.unwrap_or(false),
                               given(&reply_to), given(&gallery).map(|g| (g, gallery_index.unwrap_or(0) as usize)))
                    .await
            }
            SendGallery { room_id, gallery, caption, thread_root, count } => {
                let count = count.and_then(|c| usize::try_from(c).ok());
                self.send_gallery(&room_id, &gallery, given(&caption), given(&thread_root), count).await
            }
            React { room_id, event_id, key } => self.react(&room_id, &event_id, &key).await,
            Redact { room_id, event_id, txn_id, reason } => self.redact(&room_id, event_id, txn_id, given(&reason)).await,
            Edit { room_id, event_id, txn_id, body, emotes, mentions, rooms } => {
                self.edit(&room_id, event_id, txn_id, &body, emotes.as_ref(), mentions.as_deref().unwrap_or(&[]),
                          rooms.as_deref().unwrap_or(&[])).await
            }
            Forward { room_id, event_id, to_room } => self.forward(&room_id, &event_id, &to_room).await,
            PollVote { room_id, event_id, answers } => self.poll_vote(&room_id, &event_id, answers).await,
            PollStart { room_id, question, answers, multiple, disclosed } => {
                self.poll_start(&room_id, &question, &answers, multiple, disclosed).await
            }
            PollEnd { room_id, event_id } => self.poll_end(&room_id, &event_id).await,
            PollEdit { room_id, event_id, question, answers, multiple, disclosed } => {
                self.poll_edit(&room_id, &event_id, &question, &answers, multiple, disclosed).await
            }
            Report { room_id, event_id, reason } => self.report(&room_id, &event_id, given(&reason)).await,
            EventSource { room_id, event_id } => self.event_source(&room_id, &event_id).await,
            EditHistory { room_id, event_id } => self.edit_history(&room_id, &event_id).await,
            MarkRead { room_id, private, marker, event_id } => {
                // a receipt lost on a weak network left the count standing
                let (private, marker, event_id) = (private.unwrap_or(false), marker.unwrap_or(true), given(&event_id));
                let mut result = self.mark_read(&room_id, private, marker, event_id).await;
                for delay in MARK_READ_RETRIES {
                    let Err(e) = &result else { break };
                    tracing::info!(room = %room_id, "mark_read failed, again in {delay:?}: {e:#}");
                    tokio::time::sleep(delay).await;
                    result = self.mark_read(&room_id, private, marker, event_id).await;
                }
                result
            }
            Typing { room_id, typing } => self.typing(&room_id, typing.unwrap_or(false)).await,
            SetPresence { presence, status_msg, immediate } => {
                self.set_presence(&presence, status_msg.as_deref(), immediate.unwrap_or(true)).await
            }
            GetPresence { user_id } => self.get_presence(&user_id).await,
            GetMedia { room_id, event_id, thumb, dest_dir, index } => {
                let index = index.and_then(|i| usize::try_from(i).ok());
                self.get_media(&room_id, &event_id, thumb.unwrap_or(false), dest_dir, index).await
            }
            FetchEmote { mxc } => self.fetch_emote(&mxc).await,
            UrlPreview { room_id, link, mode } => self.url_preview(&room_id, &link, &mode).await,
            ImagePacks { room_id } => self.image_packs(&room_id).await,
            AddUserEmote { shortcode, mxc, room_id, state_key, pack_type } => {
                match pack_edit::PackTarget::from_fields(room_id.as_deref(), state_key.as_deref(), pack_type.as_deref()) {
                    Ok(t) => self.add_user_emote(&shortcode, &mxc, &t).await,
                    Err(e) => Err(e),
                }
            }
            AddUserEmoteFile { shortcode, path, w, h, room_id, state_key, pack_type } => {
                match pack_edit::PackTarget::from_fields(room_id.as_deref(), state_key.as_deref(), pack_type.as_deref()) {
                    Ok(t) => self.add_user_emote_file(&shortcode, &path, w, h, &t).await,
                    Err(e) => Err(e),
                }
            }
            PackList => self.pack_list().await,
            PackCreate { name, room_id } => self.pack_create(room_id.as_deref(), &name).await,
            PackEdit { op, room_id, state_key, pack_type, shortcode, to, emoticon, sticker } => {
                match pack_edit::PackTarget::from_fields(room_id.as_deref(), state_key.as_deref(), pack_type.as_deref()) {
                    Ok(t) => self.pack_edit(&t, &op, shortcode.as_deref(), to.as_deref(), emoticon, sticker).await,
                    Err(e) => Err(e),
                }
            }
            PackRemove { room_id, state_key, pack_type } => {
                match pack_edit::PackTarget::from_fields(room_id.as_deref(), state_key.as_deref(), pack_type.as_deref()) {
                    Ok(t) => self.pack_remove(&t).await,
                    Err(e) => Err(e),
                }
            }
            PackEnable { room_id, state_key, pack_type, enabled } => {
                self.set_pack_enabled(&room_id, &state_key, &pack_type, enabled).await
            }

            // --- rooms (rooms.rs, spaces.rs) ---
            GetNotificationMode { room_id } => self.notification_mode(&room_id).await,
            SetNotificationMode { room_id, mode } => self.set_notification_mode(&room_id, &mode).await,
            SetAccountNotifications { enabled } => self.set_account_notifications(enabled).await,
            MarkUnread { room_id } => self.mark_unread(&room_id).await,
            SetDefaultNotificationMode { kind, mode } => self.set_default_notification_mode(&kind, &mode).await,
            SetPushRule { rule, enabled } => self.set_push_rule(&rule, enabled).await,
            AddKeyword { keyword } => self.add_keyword(&keyword).await,
            RemoveKeyword { keyword } => self.remove_keyword(&keyword).await,
            SetRuleEnabled { kind, rule_id, enabled } => self.set_rule_enabled(&kind, &rule_id, enabled).await,
            SetFavourite { room_id, value } => self.set_favourite(&room_id, value.unwrap_or(true)).await,
            SetLowPriority { room_id, value } => self.set_low_priority(&room_id, value.unwrap_or(true)).await,
            SetIsDirect { room_id, value } => self.set_is_direct(&room_id, value.unwrap_or(true)).await,
            SetRoomTag { room_id, tag, value } => self.set_room_tag(&room_id, &tag, value.unwrap_or(true)).await,
            GetRoomRing { room_id } => self.room_ring(&room_id).await,
            SetRoomRing { room_id, value } => self.set_room_ring(&room_id, value).await,
            GetAutoDelete { room_id } => self.auto_delete(&room_id).await,
            SetAutoDelete { room_id, after } => self.set_auto_delete(&room_id, &after).await,
            AutoSaveConfig { on, since, autoload, max_bytes, staging_dir } => {
                self.set_auto_save_config(on, since, &autoload, max_bytes, &staging_dir)
            }
            GetAutoSave { room_id } => self.auto_save(&room_id).await,
            SetAutoSave { room_id, mode } => self.set_auto_save(&room_id, &mode).await,
            AutoSaveLoaded { room_id, event_id } => {
                // in the background: a failure is the log's, not the user's
                if let Err(e) = self.auto_save_loaded(&room_id, &event_id).await {
                    tracing::info!(room = %room_id, event = %event_id, "auto save: {e:#}");
                }
                Ok(())
            }
            PlaceSaved { path, dest_dir, event_id, auto } => {
                let placed = self.place_saved(&path, &dest_dir, &event_id, auto == Some(true)).await;
                match placed {
                    Err(e) if auto == Some(true) => {
                        tracing::info!(event = %event_id, "auto save: not placed: {e:#}");
                        Ok(())
                    }
                    other => other,
                }
            }
            JoinRoom { room_id } => self.join_room(&room_id).await,
            LeaveRoom { room_id } => self.leave_room(&room_id).await,
            LeftRooms => self.left_rooms().await,
            ForgetRoom { room_id } => self.forget_room(&room_id).await,
            ForgetRooms { room_ids } => self.forget_rooms(&room_ids).await,
            DeclineAndBlock { room_id } => self.decline_and_block(&room_id).await,
            JoinByIdOrAlias { room_or_alias, via } => self.join_by_id_or_alias(&room_or_alias, &via).await,
            PostLog { target, path, caption } => self.post_log(&target, &path, given(&caption)).await,
            RoomPreview { room_or_alias, via } => self.room_preview(&room_or_alias, &via).await,
            Knock { room_or_alias, reason, via } => self.knock(&room_or_alias, given(&reason), &via).await,
            KnockWithdraw { room_id } => self.knock_withdraw(&room_id).await,
            RoomLink { room_id } => self.room_link(&room_id).await,
            SetJoinRule { room_id, rule, allow } => self.set_join_rule(&room_id, &rule, allow).await,
            SpaceOpen { space_id } => self.space_open(&space_id).await,
            SpaceClose { space_id } => {
                self.space_close(&space_id).await;
                Ok(())
            }
            SpaceAddChild { space_id, room_id } => self.space_add_child(&space_id, &room_id).await,
            SpaceRemoveChild { space_id, room_id } => self.space_remove_child(&space_id, &room_id).await,
            SpaceLeave { space_id, with_rooms } => self.space_leave(&space_id, with_rooms.unwrap_or(false)).await,
            CreateDm { user_id, encrypted } => self.create_dm(&user_id, encrypted != Some(false)).await,
            CreateRoom { name, topic, public, alias, encrypted, space, parent, join_rule, federate, call_room } => {
                self.create_room(
                    given(&name),
                    given(&topic),
                    public.unwrap_or(false),
                    given(&alias),
                    encrypted,
                    space.unwrap_or(false),
                    given(&parent),
                    given(&join_rule),
                    federate != Some(false),
                    call_room == Some(true),
                )
                .await
            }
            RoomMembers { room_id } => self.room_members(&room_id).await,
            SetRoomName { room_id, name } => self.set_room_name(&room_id, name).await,
            SetRoomAvatar { room_id, path, w, h } => self.set_room_avatar(&room_id, &path, w, h).await,
            SetOwnAvatar { path } => self.set_own_avatar(&path).await,
            OwnRoomProfile { room_id } => self.own_room_profile(&room_id).await,
            SetOwnRoomName { room_id, name } => self.set_own_room_name(&room_id, &name).await,
            SetOwnRoomAvatar { room_id, path } => self.set_own_room_avatar(&room_id, given(&path)).await,
            SetRoomTopic { room_id, topic } => self.set_room_topic(&room_id, &topic).await,
            Invite { room_id, user_id, reason, check } => self.invite(&room_id, &user_id, given(&reason), check == Some(true)).await,
            Search { term } => self.search(&term).await,
            SearchRooms { term, server } => self.search_rooms(&term, given(&server)).await,
            SearchMessages { term, ask, next_batch } => self.search_messages(&term, ask, given(&next_batch)).await,
            SearchIndex { backfill } => self.search_index_config(backfill).await,
            RefreshRooms => self.refresh_rooms().await,
            RoomsResync => {
                self.rooms_resync();
                Ok(())
            }

            // --- encryption (verification.rs, account.rs) ---
            VerificationRequestSelf => self.verification_request_self().await,
            VerifyUser { user_id } => self.verify_user(&user_id).await,
            VerificationAccept { flow_id } => self.verification_accept(&flow_id).await,
            VerificationStartSas { flow_id } => self.verification_start_sas(&flow_id).await,
            VerificationConfirm { flow_id } => self.verification_confirm(&flow_id).await,
            VerificationMismatch { flow_id } => self.verification_mismatch(&flow_id).await,
            VerificationCancel { flow_id } => self.verification_cancel(&flow_id).await,
            VerificationShowQr { flow_id } => self.verification_show_qr(&flow_id).await,
            VerificationScanQr { flow_id, data } => self.verification_scan_qr(&flow_id, &data).await,
            VerificationQrConfirm { flow_id } => self.verification_qr_confirm(&flow_id).await,
            IdentityPin { user_id, room_id } => self.identity_pin(&user_id, given(&room_id)).await,
            IdentityWithdraw { user_id, room_id } => self.identity_withdraw(&user_id, given(&room_id)).await,
            RoomTrust { room_id } => self.room_trust(&room_id).await,
            VerifyDevice { user_id, device_id } => self.verify_device(&user_id, &device_id).await,
            SetDeviceBlocked { user_id, device_id, blocked, room_id } => {
                self.set_device_blocked(&user_id, &device_id, blocked, given(&room_id)).await
            }
            SendAnyway { room_id, devices } => {
                let devices: Vec<(String, String)> = devices.into_iter().map(|d| (d.user_id, d.device_id)).collect();
                self.send_anyway(&room_id, &devices).await
            }
            DiscardRoomKey { room_id } => self.discard_room_key(&room_id).await,
            RecoveryRecover { recovery_key } => self.recovery_recover(&recovery_key).await,
            RecoveryEnable { passphrase } => self.recovery_enable(given(&passphrase)).await,
            RecoveryReset { passphrase } => self.recovery_reset(given(&passphrase)).await,
            IdentityReset => self.identity_reset().await,
            ExportKeys { path, passphrase } => self.export_keys(path, &passphrase).await,
            ImportKeys { path, passphrase } => self.import_keys(path, &passphrase).await,
            ExportChatFull { room_id, folder, room_name, day, media, ask, words } => {
                self.export_chat_full(&room_id, folder, &room_name, &day, media, ask, words).await
            }
            ExportChatStop { ask } => {
                self.export_chat_stop(ask);
                Ok(())
            }
            ExportAndWipe { folder, day, passphrase } => self.export_and_wipe(folder, &day, &passphrase).await,

            // --- account and devices (account.rs, sync.rs) ---
            Devices => self.devices().await,
            DeleteDevice { device_id, password, session } => self.delete_device(device_id, password, session).await,
            RenameDevice { device_id, name } => self.rename_device(&device_id, &name).await,
            Profile => self.profile().await,
            SetDisplayName { name } => self.set_display_name(&name).await,
            IgnoreUser { user_id } => self.ignore_user(&user_id).await,
            UnignoreUser { user_id } => self.unignore_user(&user_id).await,
            IgnoredUsers => self.ignored_users().await,
            InviteRules => self.invite_rules().await,
            SetInviteRules { block } => self.set_invite_rules(block).await,
            SetMediaPreviewConfig { media_previews, invite_avatars } => {
                self.set_media_preview_config(media_previews.as_deref(), invite_avatars.as_deref()).await
            }
            UserInfo { user_id, room_id } => self.user_info(&user_id, given(&room_id)).await,
            AvatarFull { user_id, room_id } => self.avatar_full(&user_id, given(&room_id)).await,
            SharedRooms { user_id } => self.shared_rooms(&user_id).await,
            MemberNames { room_id, user_ids } => self.member_names(&room_id, &user_ids).await,
            Kick { room_id, user_id, reason } => self.moderate("kick", &room_id, &user_id, given(&reason)).await,
            Ban { room_id, user_id, reason } => self.moderate("ban", &room_id, &user_id, given(&reason)).await,
            Unban { room_id, user_id, reason } => self.moderate("unban", &room_id, &user_id, given(&reason)).await,
            RoomSettings { room_id } => self.room_settings(&room_id).await,
            SetUserLevel { room_id, user_id, level } => self.set_user_level(&room_id, &user_id, level).await,
            SetLevel { room_id, permission, level } => self.set_level(&room_id, &permission, level).await,
            SetHistoryVisibility { room_id, value } => self.set_history_visibility(&room_id, &value).await,
            SetGuestAccess { room_id, allowed } => self.set_guest_access(&room_id, allowed).await,
            EnableEncryption { room_id } => self.enable_encryption(&room_id).await,
            SetDirectoryVisibility { room_id, listed } => self.set_directory_visibility(&room_id, listed).await,
            SetAliases { room_id, canonical, alt } => self.set_aliases(&room_id, given(&canonical), &alt).await,
            AddAlias { room_id, alias } => self.add_alias(&room_id, &alias).await,
            RemoveAlias { room_id, alias } => self.remove_alias(&room_id, &alias).await,
            SetServerAcl { room_id, allow, deny, allow_ip_literals } => self.set_server_acl(&room_id, &allow, &deny, allow_ip_literals).await,
            UpgradeRoom { room_id, version } => self.upgrade_room(&room_id, &version).await,
            Pin { room_id, event_id, pinned } => self.pin(&room_id, &event_id, pinned).await,
            ReportRoom { room_id, reason } => self.report_room(&room_id, given(&reason)).await,
            ReportUser { user_id, reason } => self.report_user(&user_id, given(&reason)).await,
            SpaceChildSet { space_id, room_id, suggested, order } => self.space_child_set(&space_id, &room_id, suggested, order.as_deref()).await,
            SpaceReorder { space_id, room_ids } => self.space_reorder(&space_id, &room_ids).await,
            SpaceBan { space_id, user_id, reason } => self.space_ban(&space_id, &user_id, given(&reason)).await,
            SpaceLevels { space_id, user_id, permission, level, apply } => {
                self.space_levels(&space_id, given(&user_id), given(&permission), level, apply.unwrap_or(false)).await
            }
            RedactRecent { room_id, user_id, reason } => self.redact_recent(&room_id, &user_id, given(&reason)).await,
            StorageInfo => self.storage_info().await,
            ClearMedia => self.clear_media().await,
            AccountOptions => self.account_options().await,
            ChangePassword { password, new_password } => self.change_password(&password, &new_password).await,
            DeactivateAccount { password } => self.deactivate_account(&password).await,
            DeleteOtherDevices { password, session } => self.delete_other_devices(password, session).await,
            OwnQr => self.own_qr().await,
            SetTimeZone { tz } => self.set_time_zone(given(&tz)).await,

            // --- calls (call.rs) and requests to join (knock.rs) ---
            CallStart { room_id, voice, allow_calls } => {
                self.call_start(&room_id, voice.unwrap_or(false), allow_calls)
                    .await
            }
            CallMessage { data } => self.call_message(&data).await,
            CallEnd => {
                self.call_end().await;
                Ok(())
            }
            KnockAnswer { room_id, user_id, accept, ban, reason } => {
                self.knock_answer(&room_id, &user_id, accept, ban.unwrap_or(false), given(&reason)).await
            }
            KnockSeen { room_id, user_ids } => self.knock_seen(&room_id, &user_ids).await,
            CallDecline { room_id, event_id } => self.call_decline(&room_id, &event_id).await,
            RtcCall { room_id, answer } => self.rtc_call(&room_id, answer.unwrap_or(false)).await,
            RtcPick { room_id } => self.rtc_pick(&room_id).await,
            RtcHangup => {
                self.rtc_hangup().await;
                Ok(())
            }
            RtcMute { on } => self.rtc_mute(on).await,
            RtcHold { on } => self.rtc_hold(on).await,
            VoipSend { room_id, r#type, content } => self.voip_send(&room_id, &r#type, content).await,
            TurnServer => self.turn_server().await,
            DevRing { room_id } => self.dev_ring(&room_id).await,
        }
    }
}

/// The room a command puts a message into, for restricted mode's identity
/// hold (trust.rs `refuse_held_send`); none for every other command.
fn message_room(command: &Command) -> Option<&str> {
    use Command::*;
    match command {
        SendText { room_id, .. }
        | SendSticker { room_id, .. }
        | SendLocation { room_id, .. }
        | LiveLocationStart { room_id, .. }
        | SendFile { room_id, .. }
        | SendGallery { room_id, .. }
        | React { room_id, .. }
        | Edit { room_id, .. }
        | PollVote { room_id, .. }
        | PollStart { room_id, .. }
        | PollEnd { room_id, .. }
        | PollEdit { room_id, .. }
        | RetrySend { room_id, .. } => Some(room_id),
        Forward { to_room, .. } => Some(to_room),
        _ => None,
    }
}
