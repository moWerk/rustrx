// SPDX-License-Identifier: GPL-3.0-or-later
//! Spaces: rooms that group rooms (and other spaces). Joined spaces come
//! with the room list (marked is_space); this part holds what goes beyond
//! a room: a space's rooms (the server's hierarchy, through the SDK's
//! SpaceService), adding and removing them, leaving a space, who may join
//! a room or space, previews of rooms not joined, and knocking.
//! (part of `impl Core`)

use super::*;
use matrix_sdk::ruma::events::room::join_rules::{AllowRule, JoinRule, Restricted, RoomJoinRulesEventContent};
use matrix_sdk::ruma::room::{JoinRuleSummary, RoomType};
use matrix_sdk::ruma::events::StateEventType;
use matrix_sdk::ruma::OwnedServerName;
use matrix_sdk_ui::spaces::room_list::SpaceRoomListPaginationState;
use matrix_sdk_ui::spaces::{SpaceRoom, SpaceService};

/// A join rule as the UI names it.
pub(crate) fn join_rule_name(rule: Option<&JoinRule>) -> &'static str {
    match rule {
        Some(JoinRule::Invite) => "invite",
        Some(JoinRule::Knock) => "knock",
        Some(JoinRule::Public) => "public",
        Some(JoinRule::Restricted(_)) => "restricted",
        Some(JoinRule::KnockRestricted(_)) => "knock_restricted",
        Some(JoinRule::Private) => "private",
        Some(_) => "custom",
        None => "",
    }
}

fn summary_rule_name(rule: Option<&JoinRuleSummary>) -> &'static str {
    match rule {
        Some(JoinRuleSummary::Invite) => "invite",
        Some(JoinRuleSummary::Knock) => "knock",
        Some(JoinRuleSummary::Public) => "public",
        Some(JoinRuleSummary::Restricted(_)) => "restricted",
        Some(JoinRuleSummary::KnockRestricted(_)) => "knock_restricted",
        Some(JoinRuleSummary::Private) => "private",
        Some(_) => "custom",
        None => "",
    }
}

fn state_name(state: Option<RoomState>) -> &'static str {
    match state {
        Some(RoomState::Joined) => "joined",
        Some(RoomState::Invited) => "invited",
        Some(RoomState::Knocked) => "knocked",
        Some(RoomState::Left) => "left",
        Some(RoomState::Banned) => "banned",
        _ => "none",
    }
}

/// The server names in a matrix.to or matrix: link's "via" (or given
/// alone), for rooms on other servers.
pub(super) fn servers(via: &Option<Vec<String>>) -> Vec<OwnedServerName> {
    via.iter().flatten().filter_map(|s| OwnedServerName::try_from(s.as_str()).ok()).collect()
}

fn space_room_json(r: &SpaceRoom) -> Value {
    json!({
        "room_id": r.room_id.as_str(),
        "name": r.display_name,
        "topic": r.topic,
        "alias": r.canonical_alias.as_ref().map(|a| a.to_string()),
        "avatar_mxc": r.avatar_url.as_ref().map(|u| u.to_string()),
        "is_space": r.room_type == Some(RoomType::Space),
        "member_count": r.num_joined_members,
        "children": r.children_count,
        "join_rule": summary_rule_name(r.join_rule.as_ref()),
        "state": state_name(r.state),
        "suggested": r.suggested,
        "is_dm": r.is_dm.unwrap_or(false),
        "via": r.via.iter().map(|s| s.as_str()).collect::<Vec<_>>(),
    })
}

/// The spaces in a restricted rule's list (its room memberships).
pub(crate) fn allowed_spaces(rule: Option<&JoinRule>) -> Vec<OwnedRoomId> {
    match rule {
        Some(JoinRule::Restricted(r)) | Some(JoinRule::KnockRestricted(r)) => r
            .allow
            .iter()
            .filter_map(|a| match a {
                AllowRule::RoomMembership(m) => Some(m.room_id.clone()),
                _ => None,
            })
            .collect(),
        _ => Vec::new(),
    }
}

/// The list a restricted rule is written with: the spaces given (an edit),
/// else the ones the rule has now, else the room's spaces; entries of
/// other kinds the rule has now are kept as they are, whatever the spaces.
pub(crate) fn allow_list(current: Option<&JoinRule>, given: Option<Vec<OwnedRoomId>>, parents: Vec<OwnedRoomId>) -> Vec<AllowRule> {
    let kept: Vec<AllowRule> = match current {
        Some(JoinRule::Restricted(r)) | Some(JoinRule::KnockRestricted(r)) => {
            r.allow.iter().filter(|a| !matches!(a, AllowRule::RoomMembership(_))).cloned().collect()
        }
        _ => Vec::new(),
    };
    let now = allowed_spaces(current);
    let mut spaces = match given {
        Some(ids) => ids,
        None if !now.is_empty() => now,
        None => parents,
    };
    let mut seen = std::collections::HashSet::new();
    spaces.retain(|id| seen.insert(id.clone()));
    spaces.into_iter().map(AllowRule::room_membership).chain(kept).collect()
}

/// A restricted rule's list as the UI shows it: each space with its name
/// where this account knows it, and how many entries of other kinds it
/// carries (kept, not shown).
pub(crate) fn allow_json(client: &Client, rule: Option<&JoinRule>) -> Value {
    let spaces: Vec<Value> = allowed_spaces(rule)
        .iter()
        .map(|id| {
            let known = client.get_room(id);
            json!({
                "room_id": id.as_str(),
                "name": known.as_ref().map(room_name),
                "joined": known.is_some_and(|r| r.state() == RoomState::Joined),
            })
        })
        .collect();
    let other = match rule {
        Some(JoinRule::Restricted(r)) | Some(JoinRule::KnockRestricted(r)) => {
            r.allow.iter().filter(|a| !matches!(a, AllowRule::RoomMembership(_))).count()
        }
        _ => 0,
    };
    json!({"spaces": spaces, "other": other})
}

impl Core {
    /// The SDK's space service, made once per login.
    pub(crate) async fn space_service(&self) -> Result<Arc<SpaceService>> {
        let client = self.client().await?;
        let existing = self.state.lock().await.space_service.clone();
        if let Some(service) = existing {
            return Ok(service);
        }
        // made without the lock held; a logout meanwhile leaves no service behind
        let service = Arc::new(SpaceService::new(client).await);
        let mut st = self.state.lock().await;
        if st.client.is_none() {
            bail!("not logged in");
        }
        Ok(st.space_service.get_or_insert(service).clone())
    }

    /// A space's rooms, page by page until all are in, and live after that:
    /// "space_rooms" each time. Closed with space_close (a space page each).
    pub(crate) async fn space_open(&'static self, space_id: &str) -> Result<()> {
        let id = OwnedRoomId::try_from(space_id)?;
        self.space_close(space_id).await;
        let seq = {
            let mut st = self.state.lock().await;
            let n = st.space_seqs.entry(space_id.to_owned()).or_insert(0);
            *n += 1;
            *n
        };
        let service = self.space_service().await?;
        let list = service.space_room_list(id.clone()).await;
        let task = self.rt.spawn(async move {
            let (_, mut updates) = list.subscribe_to_room_updates().await;
            let emit = |rooms: Vec<Value>, loading: bool| {
                self.emit(json!({"ev": "space_rooms", "space_id": id.as_str(), "rooms": rooms, "loading": loading}));
            };
            // every page, as it comes
            loop {
                match list.pagination_state() {
                    SpaceRoomListPaginationState::Idle { end_reached: true } => break,
                    _ => {}
                }
                if let Err(e) = list.paginate().await {
                    tracing::info!(space = %id, "space: rooms: {e}");
                    break;
                }
                let rooms: Vec<Value> = list.rooms().await.iter().map(space_room_json).collect();
                emit(rooms, true);
            }
            let rooms: Vec<Value> = list.rooms().await.iter().map(space_room_json).collect();
            tracing::info!(rooms = rooms.len(), "space: rooms");
            emit(rooms, false);
            while updates.next().await.is_some() {
                let rooms: Vec<Value> = list.rooms().await.iter().map(space_room_json).collect();
                emit(rooms, false);
            }
        });
        let mut st = self.state.lock().await;
        // closed (or opened again) while the list was being made
        if st.space_seqs.get(space_id) != Some(&seq) {
            task.abort();
            return Ok(());
        }
        if let Some(old) = st.space_lists.insert(space_id.to_owned(), task) {
            old.abort();
        }
        Ok(())
    }

    pub(crate) async fn space_close(&self, space_id: &str) {
        let mut st = self.state.lock().await;
        *st.space_seqs.entry(space_id.to_owned()).or_insert(0) += 1;
        if let Some(task) = st.space_lists.remove(space_id) {
            task.abort();
        }
    }

    pub(crate) async fn space_add_child(&'static self, space_id: &str, room_id: &str) -> Result<()> {
        let service = self.space_service().await?;
        service
            .add_child_to_space(OwnedRoomId::try_from(room_id)?, OwnedRoomId::try_from(space_id)?)
            .await
            .map_err(|e| anyhow!("{e}"))?;
        // the list follows the space's state; open it anew so it shows
        self.space_open(space_id).await
    }

    pub(crate) async fn space_remove_child(&'static self, space_id: &str, room_id: &str) -> Result<()> {
        let service = self.space_service().await?;
        service
            .remove_child_from_space(OwnedRoomId::try_from(room_id)?, OwnedRoomId::try_from(space_id)?)
            .await
            .map_err(|e| anyhow!("{e}"))?;
        self.space_open(space_id).await
    }

    /// Leaves a space, alone or with all of its rooms and subspaces.
    pub(crate) async fn space_leave(&'static self, space_id: &str, with_rooms: bool) -> Result<()> {
        let id = OwnedRoomId::try_from(space_id)?;
        if !with_rooms {
            let room = self.room(space_id).await?;
            room.leave().await?;
            return Ok(());
        }
        let service = self.space_service().await?;
        let handle = service.leave_space(&id).await.map_err(|e| anyhow!("{e}"))?;
        handle.leave(|_| true).await.map_err(|e| anyhow!("{e}"))?;
        Ok(())
    }

    /// Who may join a room or space: "invite", "knock" (ask to join),
    /// "public", "restricted" (members of the spaces it allows),
    /// "knock_restricted" (those, and others may ask). The spaces: `allow`
    /// when given (the list edited on Room settings), else the list the
    /// rule has now (so switching between the last two keeps an edited
    /// list), else the room's spaces. "join_allow" with the list sent.
    pub(crate) async fn set_join_rule(&'static self, room_id: &str, rule: &str, allow: Option<Vec<String>>) -> Result<()> {
        let room = self.room(room_id).await?;
        let current = room.join_rule();
        let rule = match rule {
            "invite" => JoinRule::Invite,
            "knock" => JoinRule::Knock,
            "public" => JoinRule::Public,
            "restricted" | "knock_restricted" => {
                let given = match allow {
                    Some(ids) => Some(ids.iter().map(|id| OwnedRoomId::try_from(id.trim())).collect::<Result<Vec<_>, _>>()?),
                    None => None,
                };
                let parents = if given.is_none() && allowed_spaces(current.as_ref()).is_empty() {
                    self.parent_spaces(&room).await
                } else {
                    Vec::new()
                };
                let list = allow_list(current.as_ref(), given, parents);
                if !list.iter().any(|a| matches!(a, AllowRule::RoomMembership(_))) {
                    bail!("no space chosen whose members may join");
                }
                if rule == "restricted" {
                    JoinRule::Restricted(Restricted::new(list))
                } else {
                    JoinRule::KnockRestricted(Restricted::new(list))
                }
            }
            other => bail!("unknown join rule {other}"),
        };
        let name = join_rule_name(Some(&rule));
        let allow = allow_json(&room.client(), Some(&rule));
        room.send_state_event(RoomJoinRulesEventContent::new(rule)).await?;
        self.emit(json!({"ev": "join_allow", "room_id": room.room_id().as_str(), "rule": name, "allow": allow}));
        Ok(())
    }

    /// The spaces a room is in: those whose child it is (the space graph),
    /// and those it names as its parents.
    async fn parent_spaces(&'static self, room: &Room) -> Vec<OwnedRoomId> {
        let mut ids: Vec<OwnedRoomId> = Vec::new();
        if let Ok(service) = self.space_service().await {
            ids.extend(service.joined_parent_ids_of_child(room.room_id()).await);
        }
        if let Ok(events) = room.get_state_events(StateEventType::SpaceParent).await {
            for ev in events {
                if let matrix_sdk::deserialized_responses::RawAnySyncOrStrippedState::Sync(raw) = ev {
                    if let Ok(Some(key)) = raw.get_field::<String>("state_key") {
                        if let Ok(id) = OwnedRoomId::try_from(key) {
                            if !ids.contains(&id) {
                                ids.push(id);
                            }
                        }
                    }
                }
            }
        }
        ids
    }

    /// What a room or space is before joining it (from a link or an
    /// address): "room_preview"; when the server will not tell (a private
    /// space), ok is false and joining or asking is still offered.
    pub(crate) async fn room_preview(&'static self, id: &str, via: &Option<Vec<String>>) -> Result<()> {
        let client = self.client().await?;
        let rid = RoomOrAliasId::parse(id.trim())?;
        // an address that cannot be looked up is an error, not a private room
        let mut via = servers(via);
        let rid = Self::look_up_briefly(&client, &rid, &mut via).await?;
        match client.get_room_preview(&rid, via).await {
            Ok(p) => self.emit(json!({
                "ev": "room_preview", "room_or_alias": id, "ok": true,
                "room_id": p.room_id.as_str(),
                "name": p.name,
                "topic": p.topic,
                "alias": p.canonical_alias.map(|a| a.to_string()),
                "avatar_mxc": p.avatar_url.map(|u| u.to_string()),
                "member_count": p.num_joined_members,
                "is_space": p.room_type == Some(RoomType::Space),
                "join_rule": summary_rule_name(p.join_rule.as_ref()),
                "state": state_name(p.state),
            })),
            Err(e) => {
                tracing::info!(%id, "preview: {e}");
                self.emit(json!({"ev": "room_preview", "room_or_alias": id, "ok": false, "error": e.to_string()}));
            }
        }
        Ok(())
    }

    /// Asks to join (knocks); answered by "knocked".
    pub(crate) async fn knock(&'static self, id: &str, reason: Option<&str>, via: &Option<Vec<String>>) -> Result<()> {
        let client = self.client().await?;
        let rid = RoomOrAliasId::parse(id.trim())?;
        let mut via = servers(via);
        let rid = Self::look_up_briefly(&client, &rid, &mut via).await?;
        let room = client.knock(rid, reason.map(str::to_owned), via).await?;
        tracing::info!("knock: asked to join");
        self.emit(json!({"ev": "knocked", "room_id": room.room_id().as_str()}));
        Ok(())
    }

    /// One's own request to join withdrawn: a leave of the knocked room,
    /// as the plain request (the SDK's leave also leaves the joined
    /// rooms this one replaced). A room the store has must be a knocked
    /// one; one it does not know cannot be joined. "knock_withdrawn".
    pub(crate) async fn knock_withdraw(&'static self, room_id: &str) -> Result<()> {
        use matrix_sdk::ruma::api::client::membership::leave_room;
        let client = self.client().await?;
        let rid = RoomId::parse(room_id.trim())?;
        if let Some(room) = client.get_room(&rid) {
            if room.state() != RoomState::Knocked {
                bail!("{room_id}: no request to join to withdraw");
            }
        }
        client.send(leave_room::v3::Request::new(rid.clone())).await?;
        tracing::info!("knock: request withdrawn");
        self.emit(json!({"ev": "knock_withdrawn", "room_id": rid.as_str()}));
        Ok(())
    }

    /// A room's permalink with the servers that reach it (via), for sharing.
    pub(crate) async fn room_link(&'static self, room_id: &str) -> Result<()> {
        let room = self.room(room_id).await?;
        let link = Self::permalink(&room).await?;
        self.emit(json!({"ev": "room_link", "room_id": room_id, "link": link}));
        Ok(())
    }

    /// A room's matrix.to link: its alias, else its id with the servers
    /// that reach it (room_link, and a #room pill in a message).
    pub(crate) async fn permalink(room: &Room) -> Result<String> {
        let mut link = room.matrix_to_permalink().await?.to_string();
        // a room ID without a server (room version 12) needs a server to ask
        // there; the SDK's link named none for a room of few members, and
        // nobody on another server could join from it (the author's
        // testing room): our own server at least
        if !link.contains("via=") && room.canonical_alias().is_none() {
            if let Some(own) = room.client().user_id().map(|u| u.server_name().to_owned()) {
                link.push_str(if link.contains('?') { "&via=" } else { "?via=" });
                link.push_str(own.as_str());
            }
        }
        Ok(link)
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn id(s: &str) -> OwnedRoomId {
        OwnedRoomId::try_from(s).unwrap()
    }

    fn spaces_of(list: &[AllowRule]) -> Vec<String> {
        list.iter()
            .filter_map(|a| match a {
                AllowRule::RoomMembership(m) => Some(m.room_id.to_string()),
                _ => None,
            })
            .collect()
    }

    /// An edited list is written as given; without one the rule's own list
    /// stays (switching restricted to knock_restricted keeps an edit), and
    /// only a rule without a list takes the room's spaces. Entries of other
    /// kinds are kept whatever happens to the spaces.
    /// Planted-bugs: always take the parents (an edit is lost on the next
    /// switch); drop the custom entries; keep a duplicate.
    #[test]
    fn allow_list_keeps_an_edit_and_unknown_entries() {
        let custom: AllowRule = serde_json::from_value(json!({"type": "org.example.custom", "x": 1})).unwrap();
        let now = JoinRule::Restricted(Restricted::new(vec![AllowRule::room_membership(id("!a:x")), custom.clone()]));
        // no list given: the rule's own
        let l = allow_list(Some(&now), None, vec![id("!p:x")]);
        assert_eq!(spaces_of(&l), vec!["!a:x"]);
        assert_eq!(l.iter().filter(|a| !matches!(a, AllowRule::RoomMembership(_))).count(), 1);
        // an edit: as given, once each, the custom entry still there
        let l = allow_list(Some(&now), Some(vec![id("!b:x"), id("!c:x"), id("!b:x")]), vec![]);
        assert_eq!(spaces_of(&l), vec!["!b:x", "!c:x"]);
        assert_eq!(l.len(), 3);
        // a rule without a list: the parents
        let l = allow_list(Some(&JoinRule::Invite), None, vec![id("!p:x")]);
        assert_eq!(spaces_of(&l), vec!["!p:x"]);
        assert_eq!(allowed_spaces(Some(&JoinRule::Public)), Vec::<OwnedRoomId>::new());
    }
}
