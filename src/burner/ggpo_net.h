// FinalBurn Neo - GGPO rollback netplay (frontend-agnostic glue)
//
// The GGPO SDK itself lives in src/dep/ggpo (MIT license, see
// src/dep/ggpo/LICENSE). This module adapts it to FBNeo:
//
// * per-player input packing derived from BurnDrvGetInputInfo()
//   (digital inputs as a bitfield, analog inputs as little-endian
//   16-bit values, other inputs as one byte; BIT_GROUP_CONSTANT
//   inputs such as DIPs are not sent - they are part of the
//   save-state and both peers must start with the same settings)
// * save/load callbacks backed by BurnStateCompressOpt() with
//   ACB_RUNAHEAD|ACB_NET_OPT, so a rollback restores exactly the
//   volatile state a run-ahead frame would
// * one AdvanceOneFrame() used both for the frame the frontend
//   presents and for frames GGPO re-simulates during a rollback
//   (re-simulated frames never draw video or write audio)
//
// Upstream GGPO holds one player's inputs in a GameInput of at
// most GAMEINPUT_MAX_BYTES (9) bytes, so sessions whose packed
// input exceeds that are rejected at init instead of corrupting
// GGPO's buffers. Typical arcade fighting/beat-'em-up layouts
// pack into 2-4 bytes per player.

#if !defined(_GGPO_NET_H)
#define _GGPO_NET_H

#if defined(INCLUDE_GGPO_SUPPORT)

#define GGPO_MAX_PLAYERS		4	// GGPO_MAX_PLAYERS in ggponet.h
#define GGPO_MAX_INPUT_SIZE	9	// GAMEINPUT_MAX_BYTES in ggpo's game_input.h

// Session state, readable by frontends (run loops, OSD)
extern INT32 bGGPOActive;			// session is running
extern INT32 bGGPORunning;			// GGPO has synchronized (GGPO_EVENTCODE_RUNNING)
extern INT32 bGGPODisconnected;		// a peer disconnected; frontend should end the session
extern INT32 nGGPONumPlayers;		// players in the session (1..GGPO_MAX_PLAYERS)
extern INT32 nGGPOInputSize;		// packed bytes per player
extern INT32 nGGPOLocalPlayer;		// 0-based local player slot (set before init, default 0)
extern INT32 nGGPOFrameDelay;		// local input delay in frames (set before init, default 2)
extern INT32 nGGPOFramesAhead;		// last GGPO_EVENTCODE_TIMESYNC value

// Start a peer-to-peer session. pszRemoteSpec is a comma-separated
// list of "ipv4:port" endpoints for every non-local player, in
// player-slot order (e.g. "192.168.1.20:7001" for a 2-player game,
// "10.0.0.2:7001,10.0.0.3:7001" for a 3-player game with local P1).
// Returns 0 on success, non-zero on error (reason printed).
INT32 GGPOInit(const char* pszRemoteSpec, unsigned short nLocalPort);

// Start an offline GGPO sync-test session: every frame is run, saved,
// then replayed from the saved state and the checksums compared.
// A checksum mismatch aborts (see SyncTestBackend::RaiseSyncError).
// Exits cleanly if the savestate path is not deterministic.
INT32 GGPOSyncTestInit();

void GGPOExit();

// Poll GGPO (network, rollback). Safe to call when no frame is due.
// Rollbacks triggered here never draw or produce audio.
void GGPOIdle();

// Run one frame instead of the frontend's normal input+frame path.
// The frontend must call InputMake(true) first so the local player's
// live input values are current. bPresent != 0 presents the frame
// through VidFrame() (like the normal path); bPresent == 0 runs the
// frame without presenting (frame skipping).
// Returns: 0 = frame ran, 1 = not synchronized yet (skip presenting),
// 2 = peer disconnected, -1 = session error.
INT32 GGPODoFrame(INT32 bPresent);

#endif // INCLUDE_GGPO_SUPPORT
#endif // _GGPO_NET_H
