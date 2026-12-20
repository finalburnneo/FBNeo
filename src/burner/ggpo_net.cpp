// FinalBurn Neo - GGPO rollback netplay glue, see ggpo_net.h
#include "burner.h"

#ifdef INCLUDE_GGPO_SUPPORT
#include "ggponet.h"
#include "ggpo_net.h"

INT32 bGGPOActive = 0;
INT32 bGGPORunning = 0;
INT32 bGGPODisconnected = 0;
INT32 nGGPONumPlayers = 0;
INT32 nGGPOInputSize = 0;
INT32 nGGPOLocalPlayer = 0;
INT32 nGGPOFrameDelay = 2;
INT32 nGGPOFramesAhead = 0;

static GGPOSession* pGGPOSession = NULL;
static GGPOPlayerHandle nGGPOHandles[GGPO_MAX_PLAYERS];
static unsigned char* pGGPOSyncBuffer = NULL;	// nGGPONumPlayers * nGGPOInputSize
static INT32 bGGPOInCallback = 0;				// GGPO is re-simulating (rollback/synctest replay)
static INT32 bGGPOCheatsWereAllowed = 0;

#define GGPO_STATE_FLAGS (ACB_RUNAHEAD | ACB_NET_OPT)

// Cached driver input layout, built by GGPOBuildLayout()
static struct BurnInputInfo* pGGPOInputInfo = NULL;	// [nGameInpCount]
static INT32* pnGGPOInputPlayer = NULL;				// slot 0..3, -1 = common, -2 = excluded
static INT32* pnGGPOInputBit = NULL;				// digital: bit position, else -1
static INT32* pnGGPOInputByte = NULL;				// non-digital: byte offset, else -1
static INT32 nGGPOCommonDigitalStart = 0;			// first common bit in the bitfield
static INT32 nGGPODigitalBytes = 0;
static INT32 nGGPOPlayerAnalogMax = 0;

static INT32 GGPOPlayerOfInput(struct BurnInputInfo* bii)
{
	const char* szName = bii->szName;
	const char* szInfo = bii->szInfo;

	if (bii->nType & BIT_GROUP_CONSTANT) {
		return -2; // DIPs/constants: part of the save-state, not sent
	}
	if (szName && szName[0] == 'P' && szName[1] >= '1' && szName[1] <= '8') {
		return szName[1] - '1';
	}
	if (szInfo && (szInfo[0] == 'P' || szInfo[0] == 'p') && szInfo[1] >= '1' && szInfo[1] <= '8') {
		return szInfo[1] - '1';
	}
	return -1; // common input (coin, service, ...)
}

static void GGPOFreeLayout()
{
	if (pGGPOInputInfo) { free(pGGPOInputInfo); pGGPOInputInfo = NULL; }
	if (pnGGPOInputPlayer) { free(pnGGPOInputPlayer); pnGGPOInputPlayer = NULL; }
	if (pnGGPOInputBit) { free(pnGGPOInputBit); pnGGPOInputBit = NULL; }
	if (pnGGPOInputByte) { free(pnGGPOInputByte); pnGGPOInputByte = NULL; }
}

// Build the per-player packed layout. Returns block size, or -1 on error.
static INT32 GGPOBuildLayout()
{
	INT32 nPlayerDigital[GGPO_MAX_PLAYERS];
	INT32 nPlayerAnalog[GGPO_MAX_PLAYERS];
	INT32 nCommonDigital = 0, nCommonAnalog = 0;
	INT32 nMaxDigital = 0, nMaxAnalog = 0;
	UINT32 i;
	INT32 nPlayer;

	if (nGameInpCount == 0) {
		bprintf(PRINT_ERROR, _T("GGPO: driver has no inputs, cannot start a session\n"));
		return -1;
	}

	GGPOFreeLayout();
	pGGPOInputInfo = (struct BurnInputInfo*)calloc(nGameInpCount, sizeof(struct BurnInputInfo));
	pnGGPOInputPlayer = (INT32*)malloc(nGameInpCount * sizeof(INT32));
	pnGGPOInputBit = (INT32*)malloc(nGameInpCount * sizeof(INT32));
	pnGGPOInputByte = (INT32*)malloc(nGameInpCount * sizeof(INT32));
	if (!pGGPOInputInfo || !pnGGPOInputPlayer || !pnGGPOInputBit || !pnGGPOInputByte) {
		bprintf(PRINT_ERROR, _T("GGPO: out of memory building input layout\n"));
		GGPOFreeLayout();
		return -1;
	}

	for (nPlayer = 0; nPlayer < GGPO_MAX_PLAYERS; nPlayer++) {
		nPlayerDigital[nPlayer] = 0;
		nPlayerAnalog[nPlayer] = 0;
	}

	for (i = 0; i < nGameInpCount; i++) {
		struct BurnInputInfo* bii = &pGGPOInputInfo[i];
		INT32 nSize;

		memset(bii, 0, sizeof(*bii));
		BurnDrvGetInputInfo(bii, i);
		pnGGPOInputBit[i] = -1;
		pnGGPOInputByte[i] = -1;
		nPlayer = GGPOPlayerOfInput(bii);
		pnGGPOInputPlayer[i] = nPlayer;

		if (nPlayer == -2) {
			continue;
		}
		if (nPlayer >= GGPO_MAX_PLAYERS) {
			continue; // players 5-8: init rejects >4 player games
		}
		nSize = (bii->nType & BIT_GROUP_ANALOG) ? 2 : 1;
		if (bii->nType == BIT_DIGITAL) {
			if (nPlayer >= 0) nPlayerDigital[nPlayer]++; else nCommonDigital++;
		} else {
			if (nPlayer >= 0) nPlayerAnalog[nPlayer] += nSize; else nCommonAnalog += nSize;
		}
	}

	for (nPlayer = 0; nPlayer < GGPO_MAX_PLAYERS; nPlayer++) {
		if (nPlayerDigital[nPlayer] > nMaxDigital) nMaxDigital = nPlayerDigital[nPlayer];
		if (nPlayerAnalog[nPlayer] > nMaxAnalog) nMaxAnalog = nPlayerAnalog[nPlayer];
	}

	nGGPOCommonDigitalStart = nMaxDigital;
	nGGPODigitalBytes = (nMaxDigital + nCommonDigital + 7) / 8;
	nGGPOPlayerAnalogMax = nMaxAnalog;
	nGGPOInputSize = nGGPODigitalBytes + nMaxAnalog + nCommonAnalog;

	if (nGGPOInputSize == 0) {
		bprintf(PRINT_ERROR, _T("GGPO: no playable inputs found for this driver\n"));
		GGPOFreeLayout();
		return -1;
	}
	if (nGGPOInputSize > GGPO_MAX_INPUT_SIZE) {
		bprintf(PRINT_ERROR, _T("GGPO: packed input is %d bytes/player, upstream GGPO supports at most %d (this game has too many inputs)\n"), nGGPOInputSize, GGPO_MAX_INPUT_SIZE);
		GGPOFreeLayout();
		return -1;
	}

	// Second pass: assign bit positions and byte offsets
	{
		INT32 nNextBit[GGPO_MAX_PLAYERS];
		INT32 nNextByte[GGPO_MAX_PLAYERS];
		INT32 nNextCommonBit = nGGPOCommonDigitalStart;
		INT32 nNextCommonByte = nGGPODigitalBytes + nMaxAnalog;

		for (nPlayer = 0; nPlayer < GGPO_MAX_PLAYERS; nPlayer++) {
			nNextBit[nPlayer] = 0;
			nNextByte[nPlayer] = nGGPODigitalBytes;
		}
		for (i = 0; i < nGameInpCount; i++) {
			struct BurnInputInfo* bii = &pGGPOInputInfo[i];

			nPlayer = pnGGPOInputPlayer[i];
			if (nPlayer == -2 || nPlayer >= GGPO_MAX_PLAYERS) {
				continue;
			}
			if (bii->nType == BIT_DIGITAL) {
				pnGGPOInputBit[i] = (nPlayer >= 0) ? nNextBit[nPlayer]++ : nNextCommonBit++;
			} else if (bii->nType & BIT_GROUP_ANALOG) {
				pnGGPOInputByte[i] = (nPlayer >= 0) ? nNextByte[nPlayer] : nNextCommonByte;
				if (nPlayer >= 0) nNextByte[nPlayer] += 2; else nNextCommonByte += 2;
			} else {
				pnGGPOInputByte[i] = (nPlayer >= 0) ? nNextByte[nPlayer] : nNextCommonByte;
				if (nPlayer >= 0) nNextByte[nPlayer]++; else nNextCommonByte++;
			}
		}
	}

	return nGGPOInputSize;
}

static void GGPOPackInput(INT32 nSlot, unsigned char* pDest)
{
	UINT32 i;

	memset(pDest, 0, nGGPOInputSize);
	for (i = 0; i < nGameInpCount; i++) {
		struct BurnInputInfo* bii = &pGGPOInputInfo[i];
		INT32 nPlayer = pnGGPOInputPlayer[i];

		if (nPlayer != nSlot && nPlayer != -1) {
			continue;
		}
		if (pnGGPOInputBit[i] >= 0) {
			if (bii->pVal && *bii->pVal) {
				pDest[pnGGPOInputBit[i] >> 3] |= (1 << (pnGGPOInputBit[i] & 7));
			}
		} else if (pnGGPOInputByte[i] >= 0) {
			if (bii->nType & BIT_GROUP_ANALOG) {
				UINT16 nVal = bii->pShortVal ? *bii->pShortVal : 0;
				pDest[pnGGPOInputByte[i]] = (unsigned char)(nVal & 0xFF); // little-endian
				pDest[pnGGPOInputByte[i] + 1] = (unsigned char)(nVal >> 8);
			} else if (bii->pVal) {
				pDest[pnGGPOInputByte[i]] = *bii->pVal;
			}
		}
	}
}

static void GGPOUnpackInputs(unsigned char* pSrc)
{
	UINT32 i;
	INT32 nSlot;

	for (i = 0; i < nGameInpCount; i++) {
		struct BurnInputInfo* bii = &pGGPOInputInfo[i];
		INT32 nPlayer = pnGGPOInputPlayer[i];

		if (nPlayer == -2 || nPlayer >= GGPO_MAX_PLAYERS || nPlayer >= nGGPONumPlayers) {
			continue;
		}
		if (pnGGPOInputBit[i] >= 0) {
			INT32 nVal = 0;
			if (nPlayer >= 0) {
				unsigned char* pBlock = pSrc + nPlayer * nGGPOInputSize;
				nVal = (pBlock[pnGGPOInputBit[i] >> 3] >> (pnGGPOInputBit[i] & 7)) & 1;
			} else {
				// common digital inputs: either player can set them
				for (nSlot = 0; nSlot < nGGPONumPlayers; nSlot++) {
					unsigned char* pBlock = pSrc + nSlot * nGGPOInputSize;
					nVal |= (pBlock[pnGGPOInputBit[i] >> 3] >> (pnGGPOInputBit[i] & 7)) & 1;
				}
			}
			if (bii->pVal) *bii->pVal = nVal ? 1 : 0;
		} else if (pnGGPOInputByte[i] >= 0) {
			// common non-digital inputs come from player 1's block
			unsigned char* pBlock = pSrc + (nPlayer >= 0 ? nPlayer : 0) * nGGPOInputSize;
			if (bii->nType & BIT_GROUP_ANALOG) {
				if (bii->pShortVal) {
					*bii->pShortVal = (UINT16)pBlock[pnGGPOInputByte[i]] | ((UINT16)pBlock[pnGGPOInputByte[i] + 1] << 8);
				}
			} else if (bii->pVal) {
				*bii->pVal = pBlock[pnGGPOInputByte[i]];
			}
		}
	}
}

static INT32 GGPOChecksum(unsigned char* pBuffer, INT32 nLen)
{
	UINT32 nHash = 2166136261u; // FNV-1a
	INT32 i;

	for (i = 0; i < nLen; i++) {
		nHash ^= pBuffer[i];
		nHash *= 16777619u;
	}
	return (INT32)nHash;
}

// --- GGPO session callbacks -------------------------------------------

static bool __cdecl GGPO_BeginGame(const char*)
{
	return true;
}

static bool __cdecl GGPO_SaveGameState(unsigned char** buffer, int* len, int* checksum, int)
{
	UINT8* pBuffer = NULL;
	INT32 nLen = 0;

	if (BurnStateCompressOpt(&pBuffer, &nLen, 1, GGPO_STATE_FLAGS) || !pBuffer) {
		return false;
	}
	*buffer = pBuffer; // freed by GGPO_FreeBuffer
	*len = nLen;
	*checksum = GGPOChecksum(pBuffer, nLen);
	return true;
}

static bool __cdecl GGPO_LoadGameState(unsigned char* buffer, int len)
{
	return BurnStateDecompressOpt(buffer, len, 1, GGPO_STATE_FLAGS) == 0;
}

static bool __cdecl GGPO_LogGameState(char* filename, unsigned char* buffer, int len)
{
	FILE* fp = fopen(filename, "w");
	INT32 i;

	if (!fp) {
		return false;
	}
	fprintf(fp, "FBNeo GGPO state dump: %d bytes, checksum %d (0x%08x)\n", len, GGPOChecksum(buffer, len), (unsigned int)GGPOChecksum(buffer, len));
	for (i = 0; i < len; i++) {
		if ((i & 15) == 0) fprintf(fp, "%06x  ", i);
		fprintf(fp, "%02x ", buffer[i]);
		if ((i & 15) == 15 || i == len - 1) fprintf(fp, "\n");
	}
	fclose(fp);
	return true;
}

static void __cdecl GGPO_FreeBuffer(void* buffer)
{
	free(buffer);
}

static void GGPOAdvanceOneFrame(INT32 bPresent);

static bool __cdecl GGPO_AdvanceFrame(int)
{
	bGGPOInCallback = 1;
	GGPOAdvanceOneFrame(0);
	bGGPOInCallback = 0;
	return true;
}

static bool __cdecl GGPO_OnEvent(GGPOEvent* info)
{
	switch (info->code) {
		case GGPO_EVENTCODE_CONNECTED_TO_PEER:
			bprintf(0, _T("GGPO: connected to peer (player %d)\n"), info->u.connected.player);
			break;
		case GGPO_EVENTCODE_SYNCHRONIZING_WITH_PEER:
			if (info->u.synchronizing.count == 0) {
				bprintf(0, _T("GGPO: synchronizing with peer (player %d)...\n"), info->u.synchronizing.player);
			}
			break;
		case GGPO_EVENTCODE_SYNCHRONIZED_WITH_PEER:
			bprintf(0, _T("GGPO: synchronized with peer (player %d)\n"), info->u.synchronized.player);
			break;
		case GGPO_EVENTCODE_RUNNING:
			bGGPORunning = 1;
			bprintf(0, _T("GGPO: session running\n"));
			break;
		case GGPO_EVENTCODE_DISCONNECTED_FROM_PEER:
			bGGPORunning = 0;
			bGGPODisconnected = 1;
			bprintf(PRINT_ERROR, _T("GGPO: peer (player %d) disconnected, ending session\n"), info->u.disconnected.player);
			break;
		case GGPO_EVENTCODE_TIMESYNC:
			nGGPOFramesAhead = info->u.timesync.frames_ahead;
			break;
		case GGPO_EVENTCODE_CONNECTION_INTERRUPTED:
			bprintf(0, _T("GGPO: connection to player %d interrupted\n"), info->u.connection_interrupted.player);
			break;
		case GGPO_EVENTCODE_CONNECTION_RESUMED:
			bprintf(0, _T("GGPO: connection to player %d resumed\n"), info->u.connection_resumed.player);
			break;
		default:
			break;
	}
	return true;
}

static void GGPOAdvanceOneFrame(INT32 bPresent)
{
	INT32 nDisconnectFlags = 0;
	INT16* pSavedSound = pBurnSoundOut;

	ggpo_synchronize_input(pGGPOSession, pGGPOSyncBuffer, nGGPONumPlayers * nGGPOInputSize, &nDisconnectFlags);
	GGPOUnpackInputs(pGGPOSyncBuffer);

	if (bGGPOInCallback) {
		// Rollback / sync-test replay: never draw, never write audio
		pBurnSoundOut = NULL;
		pBurnDraw = NULL;
		BurnDrvFrame();
	} else if (bPresent) {
		if (VidFrame()) { // VidFrame() failed (no video): run the frame undrawn
			pBurnDraw = NULL;
			BurnDrvFrame();
		}
	} else {
		BurnDrvFrame();
	}
	pBurnSoundOut = pSavedSound;

	ggpo_advance_frame(pGGPOSession); // tells GGPO to save this frame's state

	if (nDisconnectFlags && !bGGPODisconnected) {
		bprintf(PRINT_ERROR, _T("GGPO: inputs from disconnected player(s), flags 0x%x\n"), nDisconnectFlags);
	}
}

static INT32 GGPOStartSession(INT32 bSyncTest, unsigned short nLocalPort)
{
	GGPOSessionCallbacks cb;
	const char* pszGame = BurnDrvGetTextA(DRV_NAME);

	memset(&cb, 0, sizeof(cb));
	cb.begin_game = GGPO_BeginGame;
	cb.save_game_state = GGPO_SaveGameState;
	cb.load_game_state = GGPO_LoadGameState;
	cb.log_game_state = GGPO_LogGameState;
	cb.free_buffer = GGPO_FreeBuffer;
	cb.advance_frame = GGPO_AdvanceFrame;
	cb.on_event = GGPO_OnEvent;

	if (bSyncTest) {
		return ggpo_start_synctest(&pGGPOSession, &cb, (char*)pszGame, nGGPONumPlayers, nGGPOInputSize, 1);
	}
	return ggpo_start_session(&pGGPOSession, &cb, pszGame, nGGPONumPlayers, nGGPOInputSize, nLocalPort);
}

static INT32 GGPOCommonInit(INT32 bSyncTest)
{
	INT32 nMaxPlayers = BurnDrvGetMaxPlayers();
	INT32 nSlot;

	if (bGGPOActive) {
		bprintf(PRINT_ERROR, _T("GGPO: session already active\n"));
		return -1;
	}
	if (nMaxPlayers > GGPO_MAX_PLAYERS) {
		bprintf(PRINT_ERROR, _T("GGPO: this game has %d players, GGPO sessions support at most %d\n"), nMaxPlayers, GGPO_MAX_PLAYERS);
		return -1;
	}
	nGGPONumPlayers = (nMaxPlayers < 1) ? 1 : nMaxPlayers;
	if (nGGPOLocalPlayer < 0 || nGGPOLocalPlayer >= nGGPONumPlayers) {
		bprintf(PRINT_ERROR, _T("GGPO: local player %d is out of range (game has %d player(s))\n"), nGGPOLocalPlayer + 1, nGGPONumPlayers);
		return -1;
	}
	if (GGPOBuildLayout() < 0) {
		nGGPONumPlayers = 0;
		nGGPOInputSize = 0;
		return -1;
	}
	if (bSyncTest && nGGPONumPlayers * nGGPOInputSize > 18) {
		// SyncTestBackend combines all players in one upstream GameInput (18 bytes)
		bprintf(PRINT_ERROR, _T("GGPO: sync test needs at most 18 input bytes total, this game needs %d\n"), nGGPONumPlayers * nGGPOInputSize);
		GGPOFreeLayout();
		nGGPONumPlayers = 0;
		nGGPOInputSize = 0;
		return -1;
	}

	pGGPOSyncBuffer = (unsigned char*)malloc(nGGPONumPlayers * nGGPOInputSize);
	if (!pGGPOSyncBuffer) {
		bprintf(PRINT_ERROR, _T("GGPO: out of memory\n"));
		GGPOFreeLayout();
		nGGPONumPlayers = 0;
		nGGPOInputSize = 0;
		return -1;
	}
	for (nSlot = 0; nSlot < GGPO_MAX_PLAYERS; nSlot++) {
		nGGPOHandles[nSlot] = GGPO_INVALID_HANDLE;
	}
	bGGPORunning = 0;
	bGGPODisconnected = 0;
	nGGPOFramesAhead = 0;
	bGGPOInCallback = 0;
	bGGPOCheatsWereAllowed = bCheatsAllowed ? 1 : 0;
	bCheatsAllowed = false; // cheats would desync the peers (same rule as Kaillera)

	if (nGGPOFrameDelay < 0) nGGPOFrameDelay = 0;
	if (nGGPOFrameDelay > 8) nGGPOFrameDelay = 8;
	return 0;
}

INT32 GGPOInit(const char* pszRemoteSpec, unsigned short nLocalPort)
{
	char szRemoteIP[GGPO_MAX_PLAYERS][32];
	unsigned short nRemotePort[GGPO_MAX_PLAYERS];
	INT32 nSlot, nRemoteIndex = 0, nRemoteCount = 0;
	INT32 nResult;

	if (GGPOCommonInit(0) != 0) {
		return -1;
	}
	if (nGGPONumPlayers < 2) {
		bprintf(PRINT_ERROR, _T("GGPO: this game only supports %d player(s), a GGPO session needs at least 2\n"), nGGPONumPlayers);
		GGPOExit();
		return -1;
	}
	if (!pszRemoteSpec || !pszRemoteSpec[0]) {
		bprintf(PRINT_ERROR, _T("GGPO: no remote endpoint given (expected \"ipv4:port\" per remote player)\n"));
		GGPOExit();
		return -1;
	}
	for (nSlot = 0; nSlot < nGGPONumPlayers; nSlot++) {
		if (nSlot != nGGPOLocalPlayer) nRemoteCount++;
	}

	// Parse and validate all remote endpoints before opening the session
	{
		char szSpec[256];
		char* pszNext;

		strncpy(szSpec, pszRemoteSpec, sizeof(szSpec) - 1);
		szSpec[sizeof(szSpec) - 1] = 0;
		pszNext = szSpec;

		while (pszNext && pszNext[0]) {
			char* pszComma = strchr(pszNext, ',');
			char* pszColon;
			unsigned long nPort;

			if (pszComma) *pszComma = 0;
			pszColon = strrchr(pszNext, ':');
			if (!pszColon || pszColon == pszNext || !pszColon[1] || nRemoteIndex >= GGPO_MAX_PLAYERS) {
				bprintf(PRINT_ERROR, _T("GGPO: bad remote endpoint \"%S\" (expected ipv4:port)\n"), pszNext);
				GGPOExit();
				return -1;
			}
			*pszColon = 0;
			nPort = strtoul(pszColon + 1, NULL, 10);
			if (nPort == 0 || nPort > 65535) {
				bprintf(PRINT_ERROR, _T("GGPO: bad remote port in \"%S:%S\"\n"), pszNext, pszColon + 1);
				GGPOExit();
				return -1;
			}
			memset(szRemoteIP[nRemoteIndex], 0, sizeof(szRemoteIP[nRemoteIndex]));
			strncpy(szRemoteIP[nRemoteIndex], pszNext, sizeof(szRemoteIP[nRemoteIndex]) - 1);
			nRemotePort[nRemoteIndex] = (unsigned short)nPort;
			nRemoteIndex++;
			pszNext = pszComma ? pszComma + 1 : NULL;
		}
	}
	if (nRemoteIndex != nRemoteCount) {
		bprintf(PRINT_ERROR, _T("GGPO: expected %d remote endpoint(s), got %d\n"), nRemoteCount, nRemoteIndex);
		GGPOExit();
		return -1;
	}

	nResult = GGPOStartSession(0, nLocalPort);
	if (nResult != GGPO_OK) {
		bprintf(PRINT_ERROR, _T("GGPO: ggpo_start_session failed (%d)\n"), nResult);
		GGPOExit();
		return -1;
	}

	nRemoteIndex = 0;
	for (nSlot = 0; nSlot < nGGPONumPlayers; nSlot++) {
		GGPOPlayer player;
		GGPOPlayerHandle handle = GGPO_INVALID_HANDLE;

		memset(&player, 0, sizeof(player));
		player.size = sizeof(player);
		player.player_num = nSlot + 1;
		if (nSlot == nGGPOLocalPlayer) {
			player.type = GGPO_PLAYERTYPE_LOCAL;
		} else {
			strncpy(player.u.remote.ip_address, szRemoteIP[nRemoteIndex], sizeof(player.u.remote.ip_address) - 1);
			player.u.remote.port = nRemotePort[nRemoteIndex];
			player.type = GGPO_PLAYERTYPE_REMOTE;
			nRemoteIndex++;
		}
		nResult = ggpo_add_player(pGGPOSession, &player, &handle);
		if (nResult != GGPO_OK || handle == GGPO_INVALID_HANDLE) {
			bprintf(PRINT_ERROR, _T("GGPO: ggpo_add_player(%d) failed (%d)\n"), nSlot + 1, nResult);
			GGPOExit();
			return -1;
		}
		nGGPOHandles[nSlot] = handle;
	}

	if (nGGPOFrameDelay > 0) {
		ggpo_set_frame_delay(pGGPOSession, nGGPOHandles[nGGPOLocalPlayer], nGGPOFrameDelay);
	}
	bGGPOActive = 1;
	bprintf(0, _T("GGPO: %d player(s), %d input byte(s) each, local P%d on port %d, frame delay %d\n"),
		nGGPONumPlayers, nGGPOInputSize, nGGPOLocalPlayer + 1, nLocalPort, nGGPOFrameDelay);
	return 0;
}

INT32 GGPOSyncTestInit()
{
	INT32 nSlot;
	INT32 nResult;

	if (GGPOCommonInit(1) != 0) {
		return -1;
	}
	nResult = GGPOStartSession(1, 0);
	if (nResult != GGPO_OK) {
		bprintf(PRINT_ERROR, _T("GGPO: ggpo_start_synctest failed (%d)\n"), nResult);
		GGPOExit();
		return -1;
	}
	for (nSlot = 0; nSlot < nGGPONumPlayers; nSlot++) {
		GGPOPlayer player;
		GGPOPlayerHandle handle = GGPO_INVALID_HANDLE;

		memset(&player, 0, sizeof(player));
		player.size = sizeof(player);
		player.player_num = nSlot + 1;
		player.type = (nSlot == nGGPOLocalPlayer) ? GGPO_PLAYERTYPE_LOCAL : GGPO_PLAYERTYPE_REMOTE;
		nResult = ggpo_add_player(pGGPOSession, &player, &handle);
		if (nResult != GGPO_OK || handle == GGPO_INVALID_HANDLE) {
			bprintf(PRINT_ERROR, _T("GGPO: sync test ggpo_add_player(%d) failed (%d)\n"), nSlot + 1, nResult);
			GGPOExit();
			return -1;
		}
		nGGPOHandles[nSlot] = handle;
	}
	bGGPOActive = 1;
	bprintf(0, _T("GGPO: sync-test session (%d player(s), %d input byte(s) each) - state save/load must be deterministic\n"), nGGPONumPlayers, nGGPOInputSize);
	return 0;
}

void GGPOExit()
{
	if (pGGPOSession) {
		ggpo_close_session(pGGPOSession);
		pGGPOSession = NULL;
	}
	if (pGGPOSyncBuffer) {
		free(pGGPOSyncBuffer);
		pGGPOSyncBuffer = NULL;
	}
	GGPOFreeLayout();
	bCheatsAllowed = bGGPOCheatsWereAllowed ? true : false;
	bGGPOActive = 0;
	bGGPORunning = 0;
	bGGPODisconnected = 0;
	nGGPONumPlayers = 0;
	nGGPOInputSize = 0;
}

void GGPOIdle()
{
	if (bGGPOActive && pGGPOSession) {
		ggpo_idle(pGGPOSession, 0);
	}
}

INT32 GGPODoFrame(INT32 bPresent)
{
	unsigned char nLocalInput[GGPO_MAX_INPUT_SIZE];
	INT32 nResult;

	if (!bGGPOActive || !pGGPOSession) {
		return -1;
	}

	// Pack the local input first: ggpo_idle() may roll back, and a rollback
	// overwrites the live input values with synchronized inputs for the
	// re-simulated frames. Packing after the idle would send those stale
	// values instead of what the frontend just polled from the devices.
	GGPOPackInput(nGGPOLocalPlayer, nLocalInput);

	ggpo_idle(pGGPOSession, 0); // network poll + any rollback (silent, undrawn)
	if (bGGPODisconnected) {
		return 2;
	}
	if (!bGGPORunning) {
		return 1; // still synchronizing: present nothing new this frame
	}
	nResult = ggpo_add_local_input(pGGPOSession, nGGPOHandles[nGGPOLocalPlayer], nLocalInput, nGGPOInputSize);
	if (!GGPO_SUCCEEDED(nResult)) {
		if (nResult == GGPO_ERRORCODE_NOT_SYNCHRONIZED) {
			bGGPORunning = 0;
			return 1;
		}
		if (nResult == GGPO_ERRORCODE_PREDICTION_THRESHOLD) {
			// Too far ahead of the peer (>8 unconfirmed frames): skip this
			// tick and retry next frame instead of killing the session
			return 1;
		}
		bprintf(PRINT_ERROR, _T("GGPO: ggpo_add_local_input failed (%d)\n"), nResult);
		return -1;
	}

	GGPOAdvanceOneFrame(bPresent);
	return 0;
}

#endif // INCLUDE_GGPO_SUPPORT
