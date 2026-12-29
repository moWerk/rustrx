// SPDX-License-Identifier: GPL-3.0-or-later
.pragma library

// Where an Element Call start goes (app.startElementCall):
//  "return"  this room's call is already open (its page is in the stack,
//            under the chat the call's minimise button showed): back to it,
//            never a second start, which would end the running call first
//  "addon"   an encrypted room without the Gecko 153 add-on: Element Call
//            would stop with E2EE_NOT_SUPPORTED, so the add-on's page instead
//  "restricted" restricted mode in a room that is or may be encrypted: the
//            SDK's widget driver sends the call's keys to every device,
//            signed or not, so no Element Call there (the core refuses too)
//  "start"   everything else; unencrypted rooms keep the system WebView
// `info` is the room's entry (rustrx.roomInfo), `next153` whether the call
// page runs on the add-on, `openCallRoom` the room of the open call page (""),
// `restricted` rustrx.restrictedMode.
var addonUrl = "https://openrepos.net/content/aviarus/sailfish-browser-next153"

function elementCallStep(info, next153, openCallRoom, roomId, restricted) {
    if (restricted === true && !(info && info.encrypted === false)) return "restricted"
    if (roomId && openCallRoom === roomId) return "return"
    if (info && info.encrypted === true && !next153) return "addon"
    return "start"
}

// An Element Call ring (app.elementRing: { account, roomId, ... }) for the
// room whose call page is open on the shown account: that call is being
// joined or runs here already, so the ring page must not go over it (it
// hid the call page and the web view stopped, 12-05: a ring that came a
// few seconds after a join from the room's line)
function ringForOpenCall(ring, openCallRoom, shownAccount) {
    return !!ring && !!openCallRoom && ring.roomId === openCallRoom && ring.account === shownAccount
}

// Whether a message of the widget driver to Element Call (JSON, as the
// call page passes it on) shows someone else in the call: a call
// membership state event (org.matrix.msc3401.call.member, or MSC4143's
// m.rtc.member) with content, from another user, in a toWidget
// update_state (the room's state, also the state there was at the start)
// or send_event request. The call page's cover goes then (the author,
// 12-05). An emptied membership is a leave; one past its "expires" is
// stale. `ownUserId` is the shown account's, `nowMs` the time.
var memberTypes = ["org.matrix.msc3401.call.member", "m.rtc.member"]
function memberJoinedIn(json, ownUserId, nowMs) {
    var m
    try { m = JSON.parse(json) } catch (e) { return false }
    if (!m || m.api !== "toWidget" || m.response !== undefined || !m.data) return false
    var events = m.action === "update_state" ? (m.data.state || [])
            : m.action === "send_event" ? [m.data] : []
    for (var i = 0; i < events.length; i++) {
        var ev = events[i]
        if (!ev || memberTypes.indexOf(ev.type) < 0 || ev.state_key === undefined) continue
        if (!ev.sender || ev.sender === ownUserId) continue
        var c = ev.content
        if (!c || typeof c !== "object" || Object.keys(c).length === 0) continue
        // the legacy form: one event per user, its devices in a list
        if (c.memberships !== undefined && !(c.memberships instanceof Array && c.memberships.length > 0)) continue
        if (typeof c.expires === "number" && typeof c.created_ts === "number" && c.created_ts + c.expires < nowMs) continue
        return true
    }
    return false
}

// Whether a message of the widget driver to Element Call (JSON, as the
// call page passes it on) is the driver's answer to our own join: the
// page's send_event of a call membership (state, or MSC4143's m.rtc.member)
// with content, answered with the sent event's id, not an error. Only
// this page sends through its driver, so it is this device's membership,
// sent: in a call room the call page's cover goes then (the author,
// 12-09), the first one in sees Element Call's own view. A delayed send
// (MSC4140, the leave Element Call schedules) has a delay_id, no event id.
function ownJoinedIn(json) {
    var m
    try { m = JSON.parse(json) } catch (e) { return false }
    if (!m || m.api !== "fromWidget" || m.action !== "send_event" || !m.data) return false
    var r = m.response
    if (!r || typeof r !== "object" || r.error !== undefined || !r.event_id) return false
    var ev = m.data
    if (memberTypes.indexOf(ev.type) < 0) return false
    var c = ev.content
    if (!c || typeof c !== "object" || Object.keys(c).length === 0) return false
    if (c.memberships !== undefined && !(c.memberships instanceof Array && c.memberships.length > 0)) return false
    return true
}

// Element Call stopped on its own error screen (a fatal error): the call
// page lifts its cover, so that screen shows instead of the spinner. Every
// fatal error ends in Element Call's error boundary, which replaces the
// call with that screen and logs it (GroupCallErrorBoundary.tsx, v0.29:
// "Error boundary caught:", then the error); older pages logged the error
// object, which carries its category and code (E2EE_NOT_SUPPORTED on
// Gecko 115, 11-18); a failed LiveKit connect (ServerUnreachable) ends
// there too, as SFU_ERROR. What it only logs (a LiveKit line on its own,
// a MissingKey before the key comes) has neither. `level` and `text` are a console line from call-bridge.js.
function fatalError(level, text) {
    if (level !== "error") return false
    var t = String(text || "")
    if (t.indexOf("Error boundary caught") === 0) return true
    return /"category":"[A-Z_]+"/.test(t) && /"code":"[A-Z0-9_]+"/.test(t)
}
