# rustrx-rtc-backend

The Matrix side of Rustrx's native calls (docs/CALLS.md "Native calls"):
matrix-rust-rtc's `MatrixBackend` over a `matrix_sdk::Client`. It is
upstream's `matrix-rtc-matrix-sdk` crate, ported to matrix-sdk 0.20, the
SDK Rustrx runs on (two matrix-sdk versions cannot share a client).

- Upstream: https://github.com/element-hq/matrix-rust-rtc, v0.6.1, commit
  `65a6303ee8772ed3cfcf118b502d70265f669e84`,
  `crates/matrix-rtc-matrix-sdk/src/sdk.rs`.
- Licence: AGPL-3.0-only, upstream's (`LICENSE`; upstream also offers
  Element's commercial licence, which does not pass on to this copy).
  Kept as its own crate so the licence of this code is the crate's, apart
  from Rustrx's GPL-3.0-or-later core (core/deny.toml allows AGPL only for
  this crate and the matrix-rtc-* crates).

## Port changes (marked "Rustrx port" in the source)

- **No sticky events.** matrix-sdk 0.20 sends MSC4354 sticky events only
  behind `unstable-msc4354` and cannot read them back (no
  `Room::sticky_events`): `send_sticky_event` refuses, and the sticky
  snapshot is empty. Calls join in the room-state format
  (`org.matrix.msc3401.call.member`), Element X's and Element Call's
  default.
- **Transports through the SDK only.** Upstream's `rtc_requests.rs` (the
  MSC4143 `/rtc/transports` request on a reqwest client of its own, no
  timeout) is left out; `rtc_transports` asks matrix-sdk's
  `discover_rtc_transports`, with the SDK's timeouts and token refresh
  (after a network dropout the own client hung a join for its whole
  budget, 2026-12-06).
- **matrix-sdk 0.20's names**: the encrypted custom to-device send comes
  with the `experimental-widgets` feature, the MSC4140 delayed-event
  requests under their `msc4140` names.
