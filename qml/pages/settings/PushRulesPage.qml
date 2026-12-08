/*
 * Copyright (C) 2026 - Timo Könnecke <github.com/moWerk>
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program. If not, see <http://www.gnu.org/licenses/>.
 */
import QtQuick 2.6
import Sailfish.Silica 1.0
import "../../components"

// The push rules editor (0.9.3 H4), Settings > Account > Notifications:
// every rule of the account in the order the server applies them
// (override, content, room, sender, underride; the core's `ruleset`, the
// same list the switches on Account read), each on or off and what it
// does. Keyword and room rules are added here and taken out with a long
// press; the server's own rules can only be switched.
Page {
    id: page

    readonly property var ruleset: rustrx.accountNotifications.ruleset || []
    readonly property var kinds: ["override", "content", "room", "sender", "underride"]

    function kindTitle(k) {
        //: push rules editor, section: rules checked first, before all others
        //% "Override rules"
        if (k === "override") return qsTrId("rustrx-se-rules-override")
        //: push rules editor, section: rules matching words in a message (keywords)
        //% "Keyword rules"
        if (k === "content") return qsTrId("rustrx-se-rules-content")
        //: push rules editor, section: rules for one room each
        //% "Room rules"
        if (k === "room") return qsTrId("rustrx-se-rules-room")
        //: push rules editor, section: rules for one sender each
        //% "Sender rules"
        if (k === "sender") return qsTrId("rustrx-se-rules-sender")
        //: push rules editor, section: the fallback rules, checked last
        //% "Underride rules"
        return qsTrId("rustrx-se-rules-underride")
    }

    // the server's own rules by a name; others by their id
    function ruleName(r) {
        // a room's own rules (room, and override for a muted one) carry its id
        if (r.kind === "room" || r.rule_id.charAt(0) === "!") return rustrx.roomInfo(r.rule_id).name || r.rule_id
        if (r.kind === "content" && !r["default"]) return r.pattern || r.rule_id
        switch (r.rule_id) {
        //: push rule: the master rule, which silences everything while on
        //% "Silence everything"
        case ".m.rule.master": return qsTrId("rustrx-la-rule-name-master")
        case ".m.rule.suppress_notices": return qsTrId("rustrx-la-rule-bot-notices")
        case ".m.rule.invite_for_me": return qsTrId("rustrx-la-rule-invites")
        //% "Joins, leaves and profile changes"
        case ".m.rule.member_event": return qsTrId("rustrx-la-rule-name-members")
        case ".m.rule.is_user_mention": return qsTrId("rustrx-la-rule-user-mention")
        case ".m.rule.contains_display_name": return qsTrId("rustrx-la-rule-display-name")
        case ".m.rule.is_room_mention":
        case ".m.rule.roomnotif": return qsTrId("rustrx-la-rule-room-mention")
        //% "Room upgrades"
        case ".m.rule.tombstone": return qsTrId("rustrx-la-rule-name-tombstone")
        //% "Reactions"
        case ".m.rule.reaction": return qsTrId("rustrx-la-rule-name-reaction")
        //% "Server access changes"
        case ".m.rule.room.server_acl": return qsTrId("rustrx-la-rule-name-acl")
        //% "Edits"
        case ".m.rule.suppress_edits": return qsTrId("rustrx-la-rule-name-edits")
        case ".m.rule.contains_user_name": return qsTrId("rustrx-la-rule-user-name")
        case ".m.rule.call": return qsTrId("rustrx-la-rule-calls")
        //% "Encrypted direct chats"
        case ".m.rule.encrypted_room_one_to_one": return qsTrId("rustrx-la-rule-name-encrypted-dm")
        case ".m.rule.room_one_to_one": return qsTrId("rustrx-la-default-dm")
        //% "Messages in groups"
        case ".m.rule.message": return qsTrId("rustrx-la-rule-name-message")
        //% "Encrypted messages in groups"
        case ".m.rule.encrypted": return qsTrId("rustrx-la-rule-name-encrypted")
        }
        return r.rule_id
    }

    // what a rule does: notifies (with a sound, highlighted), or nothing
    function actionText(r) {
        //: push rule: what it does when it matches
        //% "Silent"
        if (!r.notify) return qsTrId("rustrx-la-rule-silent")
        var parts = [
            //% "Notifies"
            qsTrId("rustrx-la-rule-notifies")
        ]
        //% "with a sound"
        if (r.sound) parts.push(qsTrId("rustrx-la-rule-sound"))
        //% "highlighted"
        if (r.highlight) parts.push(qsTrId("rustrx-la-rule-highlight"))
        return parts.join(", ")
    }

    // a refused change: the rules as the server has them again
    Connections {
        target: rustrx
        onErrorOccurred: {
            if (["set_rule_enabled", "remove_keyword", "set_notification_mode", "add_keyword"].indexOf(cmd) >= 0)
                Notices.show(app.friendlyError(cmd, message), Notice.Short)
        }
    }

    Component {
        id: roomRuleDialog
        Dialog {
            id: dialog
            property string roomId
            property string mode: "all"
            onAccepted: rustrx.command({ cmd: "set_notification_mode", room_id: roomId, mode: mode })
            Column {
                width: parent.width
                DialogHeader {
                    //: push rules editor: accept button that adds a room rule
                    //% "Add"
                    acceptText: qsTrId("rustrx-bt-rule-add")
                    title: rustrx.roomInfo(dialog.roomId).name || dialog.roomId
                }
                ChoiceBox {
                    label: qsTrId("rustrx-la-notifications")
                    value: dialog.mode
                    choices: [
                        { value: "all", text: qsTrId("rustrx-me-notify-all") },
                        { value: "mentions", text: qsTrId("rustrx-me-notify-mentions") },
                        { value: "mute", text: qsTrId("rustrx-me-notify-mute") }
                    ]
                    onChosen: dialog.mode = value
                }
                Note {
                    kind: "footnote"
                    //% "The room's notifications, as in its settings. Muted is an override rule."
                    text: qsTrId("rustrx-la-rule-room-hint")
                }
            }
        }
    }

    SilicaFlickable {
        anchors.fill: parent
        contentHeight: column.height + Theme.paddingLarge

        PullDownMenu {
            MenuItem {
                //: push rules editor, pulley: a new keyword rule
                //% "Add a keyword"
                text: qsTrId("rustrx-me-rule-add-keyword")
                onClicked: pageStack.push(Qt.resolvedUrl("KeywordsPage.qml"))
            }
            MenuItem {
                //: push rules editor, pulley: a new room rule
                //% "Add a room rule"
                text: qsTrId("rustrx-me-rule-add-room")
                onClicked: {
                    var picker = pageStack.push(Qt.resolvedUrl("../RoomPickerPage.qml"), { title: qsTrId("rustrx-me-rule-add-room") })
                    picker.picked.connect(function (account, roomId) {
                        pageStack.replace(roomRuleDialog, { roomId: roomId })
                    })
                }
            }
        }

        Column {
            id: column
            width: parent.width

            PageHeader {
                //: page title: the push rules editor
                //% "Push rules"
                title: qsTrId("rustrx-he-push-rules")
                description: rustrx.userId
            }

            Repeater {
                model: page.kinds
                Column {
                    id: section
                    readonly property string kind: modelData
                    readonly property var rules: page.ruleset.filter(function (r) { return r.kind === section.kind })
                    width: column.width
                    visible: rules.length > 0
                    SectionHeader { text: page.kindTitle(section.kind) }
                    Repeater {
                        model: section.rules
                        ListItem {
                            id: ruleRow
                            readonly property var rule: modelData
                            // a keyword or a room's rule can go; the server's own stay
                            readonly property bool removable: !rule["default"] && (rule.kind === "room" || rule.kind === "content"
                                                                                    || (rule.kind === "override" && rule.rule_id.charAt(0) === "!"))
                            width: column.width
                            contentHeight: ruleSwitch.height
                            menu: removable ? removeMenu : null
                            TextSwitch {
                                id: ruleSwitch
                                text: page.ruleName(ruleRow.rule)
                                description: page.actionText(ruleRow.rule)
                                    //: push rules editor: under the master rule, what its switch means
                                    //% "On: nothing notifies, in any of your apps."
                                    + (ruleRow.rule.rule_id === ".m.rule.master" ? "\n" + qsTrId("rustrx-la-rule-master-hint") : "")
                                checked: ruleRow.rule.enabled
                                automaticCheck: false
                                onClicked: rustrx.command({ cmd: "set_rule_enabled", kind: ruleRow.rule.kind, rule_id: ruleRow.rule.rule_id, enabled: !checked })
                                onPressAndHold: if (ruleRow.removable) ruleRow.openMenu()
                            }
                            Component {
                                id: removeMenu
                                ContextMenu {
                                    MenuItem {
                                        //: push rules editor: takes a keyword or room rule out
                                        //% "Remove"
                                        text: qsTrId("rustrx-me-rule-remove")
                                        onClicked: {
                                            var r = ruleRow.rule
                                            if (r.kind === "content") rustrx.command({ cmd: "remove_keyword", keyword: r.pattern || r.rule_id })
                                            else rustrx.command({ cmd: "set_notification_mode", room_id: r.rule_id, mode: "default" })
                                        }
                                    }
                                }
                            }
                        }
                    }
                }
            }
            Note {
                kind: "footnote"
                //% "Kept on your server: every app of this account follows them. The first rule that matches a message decides."
                text: qsTrId("rustrx-la-rules-footnote")
            }
        }
        ViewPlaceholder {
            enabled: page.ruleset.length === 0
            //% "No rules from your server yet"
            text: qsTrId("rustrx-la-rules-none")
        }
        VerticalScrollDecorator { }
    }
}
