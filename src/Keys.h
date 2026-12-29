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
#ifndef RUSTRX_KEYS_H
#define RUSTRX_KEYS_H

#include <QtGlobal>

// The names, limits and timeouts the C++ side uses, in one place. Plain
// char arrays: wrap them in QLatin1String or QString::fromLatin1 where a
// QString is wanted. The QML side has its own (qml/singletons/Tunables.qml),
// the core its own (core/).
namespace Keys {

// the JSON protocol this UI speaks, see docs/PROTOCOL.md (core: PROTO in core/src/consts.rs)
static const int kProto = 3;

// QSettings (Rustrx::settingsFile(): ~/.config/net.mowerk/harbour-rustrx/harbour-rustrx.conf), each key with its default
static const char kDebugLog[] = "debugLog";
static const bool kDebugLogDefault = true;
// restricted mode (PrivateSettings' restrictedMode, Settings > Privacy,
// MSC4153) for a new install: the one place to change it. An install with
// a login on the phone when its first value is written keeps it off
// (main.cpp); a later change of this reaches new installs only
static const bool kRestrictedModeDefault = false;
// a room's count rose before its newest message came: the notification
// waits this long at most for the message it is about (RoomLists::announce)
static const int kNotifyLatestWaitMs = 2000;
// link previews held (and links asked for) before the bridge starts over
// (Rustrx::linkPreview; the core keeps PREVIEW_CACHE of its own)
static const int kPreviewsKept = 300;
static const char kDownscaleImages[] = "downscaleImages";
static const bool kDownscaleImagesDefault = true;
// videos sent smaller: 0 as they are, else a row of kVideoTierEdge
static const char kVideoTier[] = "videoTier";
static const int kVideoTierDefault = 0;
// what goes out of a picture or video before it is sent (Exif.h, Png.h,
// Mp4.h): 0 nothing, 1 the place, 2 all metadata
static const char kMetadataLevel[] = "metadataLevel";
static const int kMetadataLevelDefault = 2;
// the switch before it (true: all of it), carried over once and removed
static const char kStripLocationOld[] = "stripLocation";
// a picture re-encoded to lose its metadata: one whose blocks could not be
// read, or a format with no stripper of its own
static const int kReencodeJpegQuality = 95;
// the invitations a notification was shown for
static const char kInvitesNotified[] = "invitesNotified";
// the inbox's mentions tapped while still unread (RoomLists::dismissInbox)
static const char kInboxDismissed[] = "inboxDismissed";
// what the lists leave out, per account (RoomLists::Hidden): spaces whose
// rooms stay out, spaces out of the Spaces tab, tags whose rooms stay out
static const char kHiddenSpaceRooms[] = "hidden/spaceRooms";
static const char kHiddenSpaces[] = "hidden/spaces";
static const char kHiddenTags[] = "hidden/tags";
// groups from before 0.4.7, removed at login: drafts/<room id> (moved into
// the store), threadsSeen/<root id without $> (the receipts tell now)
static const char kDrafts[] = "drafts";
static const char kThreadsSeen[] = "threadsSeen";
// the account shown when the app was left (Account::key)
static const char kShownAccount[] = "accounts/shown";
// all accounts in one list (off by default), and their colours on it (on)
static const char kMergedView[] = "accounts/merged";
static const char kColourAccounts[] = "accounts/colours";
// per tab: tabs/<kind>/<key>, else the key itself as the shared value
static const char kTabs[] = "tabs";
static const char kSortOrder[] = "sortOrder";
static const char kSortOrderDefault[] = "activity"; // or "unread", "name"
static const char kFavsOnTop[] = "favsOnTop";
static const bool kFavsOnTopDefault = false;
static const char kHideMuted[] = "hideMuted";
static const bool kHideMutedDefault = false;
// only rooms with something unread, only rooms that mention us
static const char kUnreadOnly[] = "unreadOnly";
static const bool kUnreadOnlyDefault = false;
static const char kMentionsOnly[] = "mentionsOnly";
static const bool kMentionsOnlyDefault = false;
// only the invitations, only the low priority rooms
static const char kInvitesOnly[] = "invitesOnly";
static const bool kInvitesOnlyDefault = false;
static const char kLowOnly[] = "lowOnly";
static const bool kLowOnlyDefault = false;
static const char kLowLast[] = "lowLast";
static const bool kLowLastDefault = true;

// our D-Bus names. The bus name has a hyphen, the path and the interface
// cannot. Also in dbus/net.mowerk.harbour_rustrx.service and the .desktop
// file; the interface again in Rustrx.h's Q_CLASSINFO (a literal only).
static const char kBusName[] = "net.mowerk.harbour-rustrx";
static const char kObjectPath[] = "/net/mowerk/harbour_rustrx";
static const char kInterface[] = "net.mowerk.harbour_rustrx";
// the share sheet calls /share/<method>, the method named in the desktop
// file's X-Share-Methods; /share stays for direct callers
static const char kSharePath[] = "/share";
static const char kShareRoomPath[] = "/share/room";
// a Rustrx proves it holds its names (NameProof.h, audit 0.8.4 IPC2 and
// IPC6); the interface again in NameProof.h's Q_CLASSINFO
static const char kProofPath[] = "/net/mowerk/harbour_rustrx/proof";
static const char kProofInterface[] = "net.mowerk.harbour_rustrx.Proof";

// UnifiedPush (the connector's own name is UnifiedPush::kConnectorName)
static const char kConnectorPath[] = "/org/unifiedpush/Connector";
static const char kDistributorPrefix[] = "org.unifiedpush.Distributor.";
// the distributor taken first when there are several, by its exact name
// (a name ending in "Foghorn" won by its suffix until 0.8.4, IPC3)
static const char kDistributorFoghorn[] = "org.unifiedpush.Distributor.Foghorn";
static const char kDistributorPath[] = "/org/unifiedpush/Distributor";
static const char kDistributorInterface[] = "org.unifiedpush.Distributor2";
// where the distributors' activation files are
static const char kDbusServicesDir[] = "/usr/share/dbus-1/services";
// a push server's Matrix gateway, and the project's common one
static const char kPushNotifyPath[] = "/_matrix/push/v1/notify";
static const char kCommonGateway[] = "https://matrix.gateway.unifiedpush.org/_matrix/push/v1/notify";
// the notification check's push to ourselves: how long it may take to
// come back through the gateway and the distributor
static const int kTestPushWaitMs = 30000;
// a gateway probe without any answer (network, TLS) is asked again this
// often, 30 s, 2 min and 8 min after, before the common gateway is taken
// as a guess (audit NET-11)
static const int kGatewayProbeRetries = 3;
static const int kGatewayProbeRetryMs = 30 * 1000;
// a push channel that went dead (docs/PUSH.md, "A dead endpoint"): a
// rise of a room's server count counts as pushed when a push came at
// most kPushSlackMs before it or within kPushWaitMs after it; only after
// kPushSettleMs from the login (not the catch-up), at most one counted
// miss per kPushMissGapMs, and kPushMisses misses in a row (any push ends
// the row) ask the distributor for a new endpoint
static const int kPushWaitMs = 2 * 60 * 1000;
static const int kPushSlackMs = 60 * 1000;
static const int kPushSettleMs = 2 * 60 * 1000;
static const int kPushMissGapMs = 10 * 60 * 1000;
static const int kPushMisses = 3;
// a new endpoint at most once per start, and not again before 1 h, then
// 4 h, 16 h and 24 h while no push came in between
static const qint64 kPushRenewWaitMs = 60 * 60 * 1000;
static const qint64 kPushRenewMaxWaitMs = 24 * 60 * 60 * 1000;

// system services
static const char kDbusService[] = "org.freedesktop.DBus";
static const char kDbusPath[] = "/org/freedesktop/DBus";
// our user units (systemd/), each started by a path unit that watches a
// request file in the config folder: the sandbox writes the file, systemd
// starts the unit (least privilege)
static const char kStandInUnit[] = "harbour-rustrx.service";
static const char kStandInPathUnit[] = "harbour-rustrx-standin.path";
static const char kStandInRequest[] = "standin-request";
static const char kOpenUnit[] = "harbour-rustrx-open.service";
static const char kOpenPathUnit[] = "harbour-rustrx-open.path";
static const char kOpenRequest[] = "open-request";
// set by the stand-in unit and by the connector's activation file
static const char kEnvBackground[] = "RUSTRX_BACKGROUND";
static const char kEnvPushWake[] = "RUSTRX_PUSH_WAKE";

// files and directories
// in the config folder: the stand-in's handover, and the background mode
// flag (systemd/harbour-rustrx.service checks it with ConditionPathExists)
static const char kHandoverFile[] = "handover.json";
// the handover file counts only this soon after the stand-in wrote it
static const qint64 kHandoverMaxAgeMs = 120000;
// what the handover file may hold (Handover::accept): the whole file, an id
// (the spec's 255 bytes), a call version, a name, a link, a text or an
// SDP offer, the shared files; a ring may end at most the longest ring
// from now, plus this: the stand-in writes its end from a coarse timer's
// remaining time, which reads up to 5 % (6 s) long
static const int kHandoverMaxBytes = 4 << 20;
static const int kHandoverMaxIdBytes = 255;
static const int kHandoverMaxVersionChars = 16;
static const int kHandoverMaxNameBytes = 1024;
static const int kHandoverMaxUriBytes = 4096;
static const int kHandoverMaxTextBytes = 1 << 20;
static const int kHandoverMaxFiles = 1000;
static const qint64 kHandoverRingSlackMs = 10000;
// a ringing call's candidates from the caller (Voip::kMaxRemoteCandidates)
static const int kHandoverMaxCandidates = 200;
static const char kBackgroundFlag[] = "background";
// in the data folder: push state, the dev command flag, the debug logs
static const char kPushStateFile[] = "push.json";
static const char kDevCommandsFlag[] = "dev-commands";
// the perf: markers (Perf.h) on, as RUSTRX_PERF=1 does
static const char kPerfFlag[] = "perf-log";
static const char kEnvPerf[] = "RUSTRX_PERF";
// the room list counts as settled once its length kept this long (perf: settled)
static const int kPerfSettleMs = 500;
static const char kLogDir[] = "logs";
// in the cache folder: the debug log collected for the share sheet
static const char kSharedLogDir[] = "shared-log";
// in the cache folder: pictures prepared for sending, recordings, shares
static const char kOutgoingDir[] = "outgoing";
// prepared files are swept after this long: the core reads a file when the
// send_file command arrives, so an hour leaves room for a send held behind
// a long video's copy (a stripped video is as large as the original); the
// files of sends still waiting are kept however long they wait
static const qint64 kOutgoingKeepMs = 60 * 60 * 1000;
static const char kVoiceDir[] = "voice";
// notifications' sender pictures, rounded (RoundAvatar::cachedFile): the
// ones used last are kept, for lines still in the events view
static const char kNotifyIconDir[] = "notification-icons";
static const int kNotifyIconKeep = 32;
static const char kSharedDir[] = "shared";
// saved media: this folder in Pictures, Videos, Music, Documents or
// Downloads (SaveFolder.h)
static const char kDownloadDir[] = "Rustrx";
// a photo or video the camera saved this recently is offered in the room
// (the composer's pill, NewMedia.h; the author, 12-19)
static const qint64 kNewMediaAgeMs = 60 * 1000;
// in the cache: a saved file waits here, in a folder of its own, until it
// is checked and placed (Media::placeSaved); emptied at every start
static const char kSaveStagingDir[] = "saving";
// received media saved by itself: at most this large, the chat's limit for
// loading a file by itself (Tunables.mediaAutoLoadMaxBytes)
static const qint64 kAutoSaveMaxBytes = 20 * 1024 * 1024;
// the sailfish-secrets plugin, loaded only where it can be
static const char kSecretsPlugin[] = "lib/librustrx-secrets.so";
static const char kSecretsSymbol[] = "rustrx_secrets_store_key2";
// asking Secrets again waits this long, so the page shows it is asking
static const int kRestoreRetryPaintMs = 150;
// the debug log's names (DebugLog::install, DebugLog::collect)
static const char kLogApp[] = "app";
static const char kLogBackground[] = "background";
static const char kLogPush[] = "push";

// timeouts and delays, in milliseconds
// the earlier process's bus name must go within this, looked at this often
static const int kNameGoneTimeoutMs = 10000;
static const int kNameGonePollMs = 100;
// the running process answers activate within this
static const int kActivateTimeoutMs = 3000;
// a running Rustrx still starting has the bus name but not yet its object:
// asked again for this long before it counts as leaving
static const int kActivateRetryMs = 10000;
// whoever holds one of Rustrx's names has this long to prove it is a
// Rustrx (a starting one answers once its event loop runs) before it
// counts as another app (NameProof.h)
static const int kProofWaitMs = 10000;
static const int kProofPollMs = 250;
// the data folder's note of the boot in which "Rustrx could not start"
// was shown (IPC6: once per boot)
static const char kNameTakenFile[] = "name-taken-boot";
// and how long that process waits for the notification to be posted
static const int kNameTakenNoteMs = 1000;
// at exit, the core gets this long to stop before the bus name goes
static const int kShutdownMs = 3000;
// glibc's malloc arenas: by default up to 8 per core, one per new thread
// (tokio's blocking threads come and go for every store access); a
// measured 55 arenas held 242 MB for 83 MB in use. Two keep it close.
static const int kMallocArenas = 2;
// the heap's free pages back to the system (malloc_trim) this long after a
// room is left or the app goes to the background, once the closed page's
// items are gone: on the C2 it gave back 6.6 and 10.4 MB of RssAnon
// (65.5 -> 58.9, 66.8 -> 56.4 MB) in 3 ms, about 1.4 MB of it used again
// 10 s later and 4 to 5 MB on opening a room again (0.8.8, the dev hook's
// {"memory": true, "trim": true})
static const int kTrimAfterMs = 3000;
// The push pause (Rustrx.cpp): with push registered, the sync stops once
// the app has been out of front (a cover, the screen off) this long; a
// push, the front or the safety check starts it again. The safety check
// looks every kPushPauseCheckMs and resumes at the first check after
// kPushPauseSafetyMs of wall time (only while the phone is awake: a timer
// does not wake a sleeping phone). Settings > App > Notifications switches
// the pause off (kPushPause, on by default).
static const int kPushPauseAfterMs = 60 * 1000;
static const qint64 kPushPauseSafetyMs = 30 * 60 * 1000;
static const int kPushPauseCheckMs = 5 * 60 * 1000;
static const char kPushPause[] = "pushPause";
static const bool kPushPauseDefault = true;
// a push-woken process quits this long after the last push, at the latest
// after kPushMaxLifeMs; a classic call ringing there holds both, and the
// process quits kPushIdleMs after its ring ended; a notification reply it
// took holds both until its answer, ReplyWait::kHoldMs at the most (main.cpp)
static const int kPushIdleMs = 30000;
static const int kPushMaxLifeMs = 120000;
// a stand-in that asked for the app waits this long for its activateWith,
// then stays, as if nothing had been asked
static const int kAppComingTimeoutMs = 15000;
// time for the close to reach the notification server before quitting
static const int kQuitDelayMs = 300;
// a quit waiting for a notification reply's answer looks again this often (ReplyWait.h)
static const int kReplyLingerLookMs = 250;
// an update installed under a running Rustrx (InstallCheck.h): its lib/
// and translations/ folders quiet this long before it is looked at; the
// stand-in then ends with this status, so its unit (Restart=on-failure)
// starts the new one; and the files are compared at most this often
static const int kInstallSettleMs = 5000;
static const int kExitUpdated = 75;
static const int kInstallCheckMs = 1000;
static const int kListNamesTimeoutMs = 2000;
static const int kRegisterTimeoutMs = 10000;

// pictures and media
// avatars: the longest side, JPEG quality (a transparent one goes as PNG)
static const int kAvatarMaxEdge = 512;
static const int kAvatarJpegQuality = 90;
// a picture made into a custom emoji: square, this many pixels a side at
// most, PNG, or JPEG of this quality when the PNG is larger than the core's
// emoji limit (256 KiB, consts.rs EMOTE_MAX_BYTES)
static const int kEmojiEdge = 256;
static const int kEmojiJpegQuality = 90;
static const int kEmojiMaxBytes = 256 * 1024;
// the crop dialog's square is read whole before its name dialog may Add
// (Media::checkEmojiCrop): this often, this far apart, while it fails
static const int kEmojiCropTries = 5;
static const int kEmojiCropRetryMs = 200;
// pictures sent with "downscale images" on: the longest side, JPEG quality
static const int kUploadMaxEdge = 2048;
static const int kUploadJpegQuality = 88;
// the thumbnail sent with a picture
static const int kThumbEdge = 800;
// the items of one gallery message (MSC4274) at most; more chosen go as
// several galleries (the core's GALLERY_MESSAGE_MAX_ITEMS)
static const int kGalleryMaxItems = 20;
static const int kThumbJpegQuality = 80;
// a video's first frame for its thumbnail: Sailfish's own helper (the
// Videos permission lets the sandbox run it), given this long before the
// video goes without
static const char kVideoFrameTool[] = "/usr/bin/thumbnaild-video";
static const int kVideoFrameMs = 5000;
// a video sent smaller is re-encoded by GStreamer's own tool (VP8 and Opus
// in WebM; the phones' hardware H.264 encoders take no file input on
// hybris and ignore the bitrate on mainline): per tier from Large to Tiny
// the longest side and the video's bitrate (bit/s), the sound's bitrate;
// it may take kVideoShrinkFactor times the video's length plus
// kVideoShrinkSlackMs before the original goes instead
static const char kVideoShrinkTool[] = "/usr/bin/gst-launch-1.0";
static const int kVideoTierEdge[] = { 1280, 960, 640, 480 };
static const int kVideoTierBitrate[] = { 2500000, 1500000, 800000, 400000 };
static_assert(sizeof kVideoTierEdge == sizeof kVideoTierBitrate, "a bitrate for every tier");
static const int kVideoShrinkAudioBitrate = 96000;
static const int kVideoShrinkFactor = 3;
static const int kVideoShrinkSlackMs = 30000;
// a custom emoji's size until QML binds emoteSize (core: height="32" in sent HTML)
static const int kDefaultEmoteSize = 32;
// the longest reaction key shown before it is cut with an ellipsis
static const int kReactionKeyMax = 24;
// shared files are copied in chunks of this
static const int kShareChunk = 1 << 20;
// a shared file is copied up to this size (a pipe or /dev/zero ends there),
// and copies older than this are removed at start
static const qint64 kShareMaxBytes = qint64(512) << 20;
static const int kSharedKeepHours = 24;
// Opus records at this rate
static const int kVoiceSampleRate = 48000;
// the debug log: about this big, then it becomes the older file; the size
// is looked at every kLogCheckEveryLines lines
static const qint64 kLogMaxSize = 1024 * 1024;
static const int kLogCheckEveryLines = 50;

// calls (Voip): an invite rings this long (Element's value); candidates go
// out together after this pause; TURN credentials are waited for this
// long; the far end's level and the packet counts are noted this often
static const int kVoipInviteLifetimeMs = 60000;
// a dial pad key's telephone-event lasts this long (a phone's key tone, RFC 4733)
static const int kVoipDtmfMs = 160;
// an incoming invite rings at most this long, whatever its sender says
static const int kVoipInviteLifetimeMaxMs = 120000;
// the caller waits this much past its invite's lifetime before it gives up:
// an answer sent just in time is still on its way (7 to 10 s across
// federation were measured, and the timer starts before the invite is out)
static const int kVoipAnswerGraceMs = 10000;
// quitting during a call: its hangup has this long to leave
static const int kVoipQuitHangupMs = 1500;
static const int kVoipCandidateBatchMs = 300;
static const int kVoipTurnWaitMs = 3000;
// an answer waits at most this long for the first Opus on our audio pad
// (Voip::answerWhenReady), then goes out without it as before
static const int kVoipAnswerCapsWaitMs = 3000;
// ICE that has failed gets this long to come back before the call ends: an
// answer can take 20 s and more over federation, and the answerer's checks
// give up after some 8 s without the caller's replies (browsers wait ~30 s)
static const int kVoipIceFailGraceMs = 30000;
static const int kVoipStatsMs = 2000;
// the stats line in the log: this often, and at once when a drop, gap or
// warning count moved or the far end's packets stopped or came back
static const int kVoipStatsLogMs = 30000;
static const int kVoipLevelMs = 500;
// the receiving jitter buffer (ms) and the Opus bitrate (bit/s)
static const int kVoipJitterMs = 100;
static const int kVoipOpusBitrate = 32000;
// sound waits at most this long (ms) in the call's queues, before the
// encoder and before the player: older sound is dropped, so a stalled link
// or a player still starting never plays it back late
static const int kVoipQueueMs = 200;
// the player's buffer (pulsesink's buffer-time) on a low-latency output
// and on the policy's media output (pulsesink's default), and its period
// (latency-time), ms: the call's sound waits there before PulseAudio.
// On sink.fast (12-05, one 3 minute call each, the counts vary a lot from
// call to call): 40 ms left 35 to 50 ms in PulseAudio and ran dry about
// ten times a minute on both phones, 80 ms 55 to 70 ms and up to nine a
// minute, 120 ms 70 to 90 ms and with the 80 ms queue 7 (Jolla Phone)
// and 10 (C2) times in 3 minutes; the old player 13 and 0
static const int kVoipPlayBufferMs = 120;
static const int kVoipPlayBufferPolicyMs = 200;
// the unsynced player's leaky queue at most (ms): nothing else drains what
// a stall (the call's start, a switch of route) piles up in front of it,
// so this is the most the call's sound can fall behind for good. 12-05:
// with kVoipQueueMs (200) the Jolla Phone kept 100 to 220 ms there; 40 ms
// dropped and ran dry two to three times as often as the old player
static const int kVoipPlayQueueMs = 80;
static const int kVoipPlayPeriodMs = 10;
// echo cancelling (Speex): its rate, frame and how long an echo it learns
static const int kVoipAecRate = 16000;
static const int kVoipAecFrameMs = 10;
static const int kVoipAecTailMs = 300;
// the far end's audio waits at most this long for the microphone's frames
static const int kVoipAecQueueMs = 120;
// video calls (0.8.9): what the camera gives (the sensor's landscape size,
// turned upright after), how often a frame goes out, VP8's bitrate (bit/s)
// and its key frames (in frames; the far end also asks for them); VP8's
// payload type when we offer (Chrome's and nheko's 96)
static const int kVoipVideoWidth = 640;
static const int kVoipVideoHeight = 480;
static const int kVoipVideoFps = 15;
static const int kVoipVideoBitrate = 500000;
static const int kVoipVideoKeyframeFrames = 45;
static const int kVoipVideoPt = 96;
// a video with no frame for this long counts as stopped (the far end
// turned its camera off without saying so, or the link stalls)
static const int kVoipVideoIdleMs = 2000;
// a call's CPU keepalive is renewed this often until MCE names its period
static const int kCallKeepAliveRenewMs = 60000;
// calls only through the homeserver's relay (TURN): the peer never sees
// this phone's addresses, and in an unencrypted room they never enter the
// room's history. On by default (the author, audit 0.8.4 NET-8; Element
// has it off); only a switch the user flipped is stored, so everyone who
// never touched it gets this default
static const char kVoipRelayOnly[] = "callsRelayOnly";
static const bool kVoipRelayOnlyDefault = true;
// a classic call where the homeserver offers no relay (TURN): a public
// STUN server finds this phone's internet address, which it then learns.
// Off by default (the author, 12-07: privacy); with relay only it is
// never asked (relay only never uses STUN)
static const char kVoipFallbackStun[] = "callsFallbackStun";
static const bool kVoipFallbackStunDefault = false;
// Element's fallback ("call assist"), the one Element Web and Element X offer
static const char kVoipFallbackStunUrl[] = "stun://turn.matrix.org:3478";
// the call's route (CallRoute): a step PulseAudio has not finished in this
// long is given up; quitting gives a pending restore this long
static const int kCallRouteTimeoutMs = 3000;
static const int kCallRouteQuitWaitMs = 1500;
// after the far end's player starts, when to look for its stream and move
// it to the call's sink (PulseAudio makes it a moment later; its news of
// the new stream does the same where it comes)
static const int kCallRouteFollowMs[] = { 300, 1000, 2500 };
// a call's streams moved back to the call's sink at most this often in one
// call: a policy that keeps moving them away wins instead of a loop
static const int kCallRouteMaxMoves = 24;

}

#endif
