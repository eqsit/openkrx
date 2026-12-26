#include "krx_tas.h"

#include <game/client/krx/replay_fake_aim.h>

#include <base/hash.h>
#include <base/io.h>
#include <base/log.h>
#include <base/str.h>
#include <base/time.h>

#include <engine/client.h>
#include <engine/console.h>
#include <engine/http.h>
#include <engine/serverbrowser.h>
#include <engine/shared/config.h>
#include <engine/storage.h>

#include <game/client/gameclient.h>
#include <game/client/prediction/entities/character.h>
#include <game/client/prediction/entities/dragger.h>
#include <game/client/prediction/entities/laser.h>
#include <game/client/prediction/entities/pickup.h>
#include <game/client/prediction/entities/projectile.h>
#include <game/collision.h>
#include <game/mapitems.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <ctime>
#include <filesystem>
#include <memory>

#if defined(CONF_FAMILY_WINDOWS)
#include <windows.h>
#elif defined(CONF_PLATFORM_LINUX)
#include <unistd.h>
#endif

namespace OpenKrx
{
	namespace
	{
		// Publish only complete files and never replace an existing replay or
		// backup, even if another conversion finishes between scanning and saving.
		bool SaveNewReplayFile(IStorage *pStorage, const std::string &Path, const void *pData, unsigned Size)
		{
			namespace fs = std::filesystem;
			char aFull[IO_MAX_PATH_LENGTH], aTemp[IO_MAX_PATH_LENGTH];
			pStorage->GetCompletePath(IStorage::TYPE_SAVE, Path.c_str(), aFull, sizeof(aFull));
			if(str_length(aFull) + 32 >= IO_MAX_PATH_LENGTH)
				return false;
			std::error_code Error;
			const auto Target = fs::path(reinterpret_cast<const char8_t *>(aFull));
			fs::create_directories(Target.parent_path(), Error);
			if(Error)
				return false;
			IStorage::FormatTmpPath(aTemp, sizeof(aTemp), aFull);
			const auto Temporary = fs::path(reinterpret_cast<const char8_t *>(aTemp));
			if(!fs::create_directory(Temporary, Error))
				return false;
			str_append(aTemp, "/data");
			const auto FilePath = Temporary / "data";
			bool Saved = false;
			if(IOHANDLE File = io_open(aTemp, IOFLAG_WRITE))
			{
				const bool Wrote = io_write(File, pData, Size) == Size;
				if(io_close(File) == 0 && Wrote)
				{
					fs::create_hard_link(FilePath, Target, Error);
					// Some volumes do not support hard links. The default copy
					// mode also fails if the destination already exists.
					Saved = !Error || fs::copy_file(FilePath, Target, Error);
				}
				fs::remove(FilePath, Error);
			}
			fs::remove(Temporary, Error);
			return Saved;
		}

		bool Frozen(const CCharacter *pCharacter)
		{
			return pCharacter && (pCharacter->m_FreezeTime > 0 || pCharacter->Core()->m_DeepFrozen || pCharacter->Core()->m_IsInFreeze);
		}

		bool AutoReplayFrozen(CGameClient *pGameClient, int Id)
		{
			if(Id < 0 || Id >= MAX_CLIENTS)
				return false;
			const auto *pCharacter = pGameClient->KrxGameWorld().GetCharacterById(Id);
			if(!pCharacter)
				return false;
			const auto &Server = pGameClient->Client()->ServerInfo();
			if(pGameClient->m_Snap.m_pLocalInfo && !pGameClient->m_GameWorld.m_WorldConfig.m_IsFNG &&
				!str_find(Server.m_aGameType, "fng") && str_find(Server.m_aName, "DDNet"))
				return Frozen(pCharacter);
			return pCharacter->m_FreezeTime > 0 || pGameClient->m_Snap.m_aCharacters[Id].m_Cur.m_Weapon == WEAPON_NINJA;
		}

		void SetTasPredictionFlags(CGameWorld &World)
		{
			// 2e75c0 explicitly enables these flags for the TAS wrapper,
			// independently of the live client's anti-ping preferences.
			World.m_WorldConfig.m_PredictTiles = true;
			World.m_WorldConfig.m_PredictFreeze = 1;
			World.m_WorldConfig.m_PredictWeapons = true;
			World.m_WorldConfig.m_PredictDDRace = true;
			World.m_WorldConfig.m_KrxPrediction = true;
		}
		bool TouchesRaceTile(const CCollision &Collision, const CCharacter &Character, int Tile)
		{
			const int Point = Collision.GetPureMapIndex(Character.Core()->m_Pos);
			if(Collision.GetTileIndex(Point) == Tile || Collision.GetFrontTileIndex(Point) == Tile)
				return true;
			// 2e7ce0 tests the current point before the crossed segment,
			// independently for start and finish.
			for(int Index : Collision.GetMapIndices(Character.m_PrevPos, Character.Core()->m_Pos))
				if(Collision.GetTileIndex(Index) == Tile || Collision.GetFrontTileIndex(Index) == Tile)
					return true;
			return false;
		}
		// Ultimate compares the frame count with used physical bytes / 64.
		// Our rewind history also retains whole worlds, so bound those separately.
		struct CReplayLimits
		{
			uint64_t m_Frames;
			uint64_t m_Bytes;
		};

		CReplayLimits ReplayLimits()
		{
			uint64_t Total = 0, Available = 0;
#if defined(CONF_FAMILY_WINDOWS)
			MEMORYSTATUSEX Memory{};
			Memory.dwLength = sizeof(Memory);
			if(GlobalMemoryStatusEx(&Memory))
			{
				Total = Memory.ullTotalPhys;
				Available = Memory.ullAvailPhys;
			}
#elif defined(CONF_PLATFORM_LINUX)
			const long Pages = sysconf(_SC_PHYS_PAGES);
			const long FreePages = sysconf(_SC_AVPHYS_PAGES);
			const long PageSize = sysconf(_SC_PAGESIZE);
			if(Pages > 0 && FreePages >= 0 && PageSize > 0)
			{
				Total = (uint64_t)Pages * PageSize;
				Available = (uint64_t)FreePages * PageSize;
			}
#endif
			if(!Total || Total <= Available)
				return {1000000, 256ULL << 20};
			return {(Total - Available) / 64, std::min<uint64_t>(Total / 16, 2ULL << 30)};
		}

		size_t SnapshotBytes(CGameWorld &World)
		{
			size_t Bytes = sizeof(CGameWorld) + sizeof(std::shared_ptr<CGameWorld>) + 3 * sizeof(int) + sizeof(size_t) + 2 * sizeof(CReplayFrame);
			Bytes += World.m_Core.m_vSwitchers.size() * sizeof(SSwitchers);
			auto AddEntities = [&](int Type, size_t EntityBytes) {
				for(CEntity *pEntity = World.FindFirst(Type); pEntity; pEntity = pEntity->TypeNext())
					Bytes += EntityBytes;
			};
			AddEntities(CGameWorld::ENTTYPE_CHARACTER, sizeof(CCharacter));
			AddEntities(CGameWorld::ENTTYPE_PROJECTILE, sizeof(CProjectile));
			AddEntities(CGameWorld::ENTTYPE_LASER, sizeof(CLaser));
			AddEntities(CGameWorld::ENTTYPE_PICKUP, sizeof(CPickup));
			AddEntities(CGameWorld::ENTTYPE_DRAGGER, sizeof(CDragger));
			return Bytes;
		}

		std::shared_ptr<CGameWorld> Snapshot(const CGameWorld &World)
		{
			auto pCopy = std::make_shared<CGameWorld>();
			pCopy->CopyWorldIsolated(&World);
			return pCopy;
		}
	}

	bool CKrxTas::Active() const { return g_Config.m_KrxRecordReplay && m_pWorld != nullptr; }
	CKrxTas::~CKrxTas()
	{
		CancelPathFinding();
		StopVaultWorker();
		StopConversionWorker();
		StopAnalysisWorker();
	}
	CGameWorld *CKrxTas::RenderWorld() { return Active() ? m_pWorld.get() : &GameClient()->m_PredictedWorld; }
	CGameWorld *CKrxTas::PreviousRenderWorld() { return Active() ? m_pPreviousWorld.get() : &GameClient()->m_PrevPredictedWorld; }

	float CKrxTas::IntraTick() const
	{
		const int Tps = g_Config.m_KrxTasRewind || g_Config.m_KrxTasForward ? 50 : g_Config.m_KrxTasTps;
		const float Interval = (float)(int)(1000.0f / Tps);
		const float Milliseconds = (float)((time_get_nanoseconds().count() - m_LastStep) / 1000000);
		const float Intra = std::clamp(Milliseconds, 0.0f, Interval) / Interval;
		return g_Config.m_KrxTasRewind ? -Intra : Intra;
	}

	void CKrxTas::OnShutdown()
	{
		StopAnalysisWorker();
		CancelPathFinding();
		StopVaultWorker();
		StopConversionWorker();
		if(m_pVaultRequest && !m_pVaultRequest->Done())
			m_pVaultRequest->Abort();
	}

	void CKrxTas::Message(const char *pMessage, int Type, const char *pTitle)
	{
		m_Status = pMessage;
		Console()->Print(IConsole::OUTPUT_LEVEL_STANDARD, "TAS", pMessage);
		if(!str_startswith(pMessage, "record="))
			GameClient()->m_KrxMiscPreTas.Notify(Type, pTitle, pMessage);
	}

	void CKrxTas::OnConsoleInit()
	{
		Console()->Register("openkrx_tas_status", "", CFGFLAG_CLIENT, [](IConsole::IResult *, void *pUser) {
		auto *pSelf = static_cast<CKrxTas *>(pUser);
		auto *pGameClient = pSelf->GameClient();
		const int Slot = g_Config.m_ClDummy;
		const int Id = pGameClient->m_aLocalIds[Slot];
		auto *pLive = pGameClient->m_GameWorld.GetCharacterById(Id);
		auto *pTas = pSelf->m_pWorld ? pSelf->m_pWorld->GetCharacterById(Id) : nullptr;
		const vec2 Live = pLive ? pLive->Core()->m_Pos : vec2(0, 0), Tas = pTas ? pTas->Core()->m_Pos : vec2(0, 0);
		char aLine[1024];
		str_format(aLine, sizeof(aLine), "record=%d pause=%d frames=%d dummy_frames=%d playback=%d tas_tick=%d tas_pos=%.6f,%.6f live_pos=%.6f,%.6f flow=%d fent=%d", g_Config.m_KrxRecordReplay, g_Config.m_KrxTasPause, (int)pSelf->m_Replay.m_aFrames[0].size(), (int)pSelf->m_Replay.m_aFrames[1].size(), pSelf->m_PlaybackTick, pSelf->m_pWorld ? pSelf->m_pWorld->GameTick() : -1, Tas.x, Tas.y, Live.x, Live.y, pSelf->m_FlowField.Ready(), pGameClient->m_Fent.Running());
		pSelf->Message(aLine);
			int Tunnels = 0;
			for(auto Value : pSelf->m_vTunnels) Tunnels += Value != 0;
			str_format(aLine, sizeof(aLine), "tas_detail frozen=%d deep=%d id0=%d id1=%d goal=%.1f,%.1f tunnels=%d intra=%.4f", pTas ? pTas->m_FreezeTime : 0, pTas ? pTas->Core()->m_DeepFrozen : 0, pSelf->m_aIds[0], pSelf->m_aIds[1], pSelf->m_Goal.x, pSelf->m_Goal.y, Tunnels, pSelf->IntraTick());
			pSelf->Console()->Print(IConsole::OUTPUT_LEVEL_STANDARD, "TAS", aLine); }, this, "Inspect current TAS and Fent state");
		Console()->Register("krx_clearreplay", "", CFGFLAG_CLIENT, [](IConsole::IResult *, void *pUser) { static_cast<CKrxTas *>(pUser)->ClearReplay(); }, this, "Clear current TAS replay");
		Console()->Register("krx_deletereplay", "s[name]", CFGFLAG_CLIENT, [](IConsole::IResult *pResult, void *pUser) { static_cast<CKrxTas *>(pUser)->DeleteReplay(pResult->GetString(0)); }, this, "Delete selected local replay");
		Console()->Register("krx_validatereplay", "", CFGFLAG_CLIENT, [](IConsole::IResult *, void *pUser) { static_cast<CKrxTas *>(pUser)->ValidateReplay(); }, this, "Validate replay positions with prediction physics");
		Console()->Register("krx_removeuseless", "", CFGFLAG_CLIENT, [](IConsole::IResult *, void *pUser) { static_cast<CKrxTas *>(pUser)->RemoveUselessMoves(); }, this, "Remove unnecessary hook and jump inputs from the current TAS replay");
		Console()->Register("krx_tasaddfakeaim", "", CFGFLAG_CLIENT, [](IConsole::IResult *, void *pUser) { static_cast<CKrxTas *>(pUser)->AddFakeAim(); }, this, "Add fake aim to current replay");
		Console()->Register("krx_getreplaytime", "", CFGFLAG_CLIENT, [](IConsole::IResult *, void *pUser) { static_cast<CKrxTas *>(pUser)->GetReplayTime(); }, this, "Compute race finish time of current replay");
		Console()->Register("krx_convertreplays", "", CFGFLAG_CLIENT, [](IConsole::IResult *, void *pUser) { static_cast<CKrxTas *>(pUser)->ConvertLegacyReplays(); }, this, "Convert legacy JSON replays to TAS");
		Console()->Register("krx_syncvault", "", CFGFLAG_CLIENT, [](IConsole::IResult *, void *pUser) { static_cast<CKrxTas *>(pUser)->SyncVault(); }, this, "Synchronize the original KRX replay vault");
	}

	void CKrxTas::OnReset()
	{
		StopAnalysisWorker();
		CancelPathFinding();
		ClearReplay();
		m_pWorld.reset();
		m_pPreviousWorld.reset();
		m_pInitialWorld.reset();
		m_WasRecording = m_PlaybackWasActive = false;
		m_RewindHeld = m_ForwardHeld = false;
		m_aIds = {-1, -1};
		m_aReplayInputSlots = {0, 1};
		m_LastReplayTimeTicks = 0;
		g_Config.m_KrxRecordReplay = g_Config.m_KrxLoadReplay = 0;
		g_Config.m_KrxTasRewind = g_Config.m_KrxTasForward = g_Config.m_KrxTasRespawn = 0;
		m_LastPlaybackGameTick = -1;
	}

	void CKrxTas::OnMapLoad()
	{
		StopAnalysisWorker();
		CancelPathFinding();
		m_FlowField.Resize(Collision()->GetWidth(), Collision()->GetHeight());
		m_vTunnels.assign((size_t)Collision()->GetWidth() * Collision()->GetHeight(), 0);
		m_Goal = m_LastBrush = vec2(0, 0);
		m_NoFinish = false;
		m_EditorBrushValid = false;
		m_PathDirty = true;
		RefreshFiles();
	}

	void CKrxTas::ClearReplay()
	{
		m_Replay = {};
		ClearSnapshots();
		m_PlaybackTick = 0;
		m_LastPlaybackGameTick = -1;
		m_PlaybackWasActive = false;
		GameClient()->m_Aimbot.ResetTasAim();
		GameClient()->m_RescueBots.ResetTasAim();
		m_StartTick = m_FinishTick = 0;
		m_ReplayFinishTicks = 0;
		m_OverwriteName.clear();
		g_Config.m_KrxLoadReplay = 0;
	}

	void CKrxTas::InitializeWorld(const CGameWorld &Source, bool PredictPlayers)
	{
		str_timestamp_format(m_aRecordingStamp, sizeof(m_aRecordingStamp), "%Y_%m_%d-%H_%M");
		m_pWorld = std::make_unique<CGameWorld>();
		m_pPreviousWorld = std::make_unique<CGameWorld>();
		m_WorldEffects = g_Config.m_KrxTasShowEffects != 0;
		m_pInitialWorld = std::make_unique<CGameWorld>();
		m_pWorld->CopyWorldIsolated(&Source);
		SetTasPredictionFlags(*m_pWorld);
		m_pWorld->m_WorldConfig.m_KrxExplosionStrengthValid = true;
		m_pWorld->m_WorldConfig.m_KrxExplosionStrength = GameClient()->m_aTuning[g_Config.m_ClDummy].m_ExplosionStrength;
		if(!PredictPlayers)
			for(int Id = 0; Id < MAX_CLIENTS; ++Id)
				if(Id != m_aIds[0] && Id != m_aIds[1])
					if(auto *pCharacter = m_pWorld->GetCharacterById(Id))
						m_pWorld->RemoveCharacter(pCharacter);
		m_pPreviousWorld->CopyWorldIsolated(m_pWorld.get());
		m_pInitialWorld->CopyWorldIsolated(m_pWorld.get());
		m_LastStep = 0;
		m_LastAutoSave = GameClient()->m_GameWorld.GameTick();
	}

	bool CKrxTas::HasSnapshotRoom() const
	{
		const size_t Used = m_vSnapshotBytes.empty() ? 0 : m_vSnapshotBytes.back();
		static thread_local CReplayLimits Limits{};
		if(m_vWorlds.size() % 256 == 0 || !Limits.m_Bytes)
			Limits = ReplayLimits();
		return m_vWorlds.size() < Limits.m_Frames &&
		       Used < Limits.m_Bytes && SnapshotBytes(*m_pWorld) <= Limits.m_Bytes - Used;
	}

	void CKrxTas::StoreSnapshot()
	{
		const size_t Used = m_vSnapshotBytes.empty() ? 0 : m_vSnapshotBytes.back();
		m_vWorlds.push_back({Snapshot(*m_pWorld), m_StartTick, m_FinishTick, m_ReplayFinishTicks});
		m_vSnapshotBytes.push_back(Used + SnapshotBytes(*m_pWorld));
	}

	bool CKrxTas::RemoveUselessMoves()
	{
		if(!m_pInitialWorld || m_Replay.m_aFrames[0].empty() || g_Config.m_KrxLoadReplay ||
			(g_Config.m_KrxRecordReplay && !g_Config.m_KrxTasPause))
		{
			Message("TAS: Pause recording or load a valid replay on its map first.", 2);
			return false;
		}
		CReplay Edited = m_Replay;
		if(!RemoveReplayUselessMoves(Edited, *m_pInitialWorld, m_aIds, GameClient()->KrxEngine()))
		{
			Message("TAS: Could not remove useless moves. Replay unchanged.", 2);
			return false;
		}

		// Replaying the edited inputs also refreshes their hook and jump
		// state in the rewind snapshots, even when positions are identical.
		auto pPrevious = std::move(m_pPreviousWorld);
		auto pCurrent = std::move(m_pWorld);
		auto vWorlds = std::move(m_vWorlds);
		auto vSnapshotBytes = std::move(m_vSnapshotBytes);
		const int OldStart = m_StartTick, OldFinish = m_FinishTick, OldDuration = m_ReplayFinishTicks;
		m_StartTick = m_FinishTick = m_ReplayFinishTicks = 0;
		m_pWorld = std::make_unique<CGameWorld>();
		m_pPreviousWorld = std::make_unique<CGameWorld>();
		m_pWorld->CopyWorldIsolated(m_pInitialWorld.get());
		const size_t End = std::max(Edited.m_aFrames[0].size(), Edited.m_aFrames[1].size());
		for(size_t Frame = 0; Frame < End; ++Frame)
		{
			std::array<CNetObj_PlayerInput, 2> aInputs{};
			unsigned Mask = 0;
			for(int Track = 0; Track < 2; ++Track)
				if(Frame < Edited.m_aFrames[Track].size())
				{
					const int Slot = m_aReplayInputSlots[Track];
					aInputs[Slot] = Edited.m_aFrames[Track][Frame].m_Input;
					Mask |= 1U << Slot;
				}
			Step(aInputs, false, false, 2, Mask);
			if(!HasSnapshotRoom())
			{
				m_pWorld = std::move(pCurrent);
				m_pPreviousWorld = std::move(pPrevious);
				m_vWorlds = std::move(vWorlds);
				m_vSnapshotBytes = std::move(vSnapshotBytes);
				m_StartTick = OldStart;
				m_FinishTick = OldFinish;
				m_ReplayFinishTicks = OldDuration;
				Message("TAS: Could not rebuild rewind snapshots. Replay unchanged.");
				return false;
			}
			StoreSnapshot();
		}
		m_Replay = std::move(Edited);
		Message("TAS: Removed useless moves.");
		return true;
	}

	void CKrxTas::ClearSnapshots()
	{
		m_vWorlds.clear();
		m_vSnapshotBytes.clear();
	}

	void CKrxTas::AppendFrame(const std::array<CNetObj_PlayerInput, 2> &aInputs)
	{
		if(m_Replay.m_AimPrepared)
			ResetReplayFakeAim(m_Replay);
		for(int Slot = 0; Slot < 2; ++Slot)
			if(auto *pCharacter = m_pWorld->GetCharacterById(m_aIds[Slot]))
				if(pCharacter->Core()->m_Pos != vec2(0, 0))
					m_Replay.m_aFrames[Slot].push_back({aInputs[m_aReplayInputSlots[Slot]], pCharacter->Core()->m_Pos});
		StoreSnapshot();
	}

	void CKrxTas::Step(const std::array<CNetObj_PlayerInput, 2> &aInputs, bool Record, bool Events, int InputCount, unsigned InputMask)
	{
		if(Record && !HasSnapshotRoom())
		{
			g_Config.m_KrxRecordReplay = 0;
			Message("TAS: Recording stopped at the snapshot memory limit.");
			return;
		}
		if(!m_pWorld)
			return;
		m_pPreviousWorld->CopyWorldIsolated(m_pWorld.get());
		for(int Slot = 0; Slot < 2; ++Slot)
			if(m_aReplayInputSlots[Slot] < InputCount && (InputMask & (1u << m_aReplayInputSlots[Slot])))
				if(auto *pCharacter = m_pWorld->GetCharacterById(m_aIds[Slot]))
					pCharacter->OnDirectInput(&aInputs[m_aReplayInputSlots[Slot]]);
		++m_pWorld->m_GameTick;
		for(int Slot = 0; Slot < 2; ++Slot)
			if(m_aReplayInputSlots[Slot] < InputCount && (InputMask & (1u << m_aReplayInputSlots[Slot])))
				if(auto *pCharacter = m_pWorld->GetCharacterById(m_aIds[Slot]))
					pCharacter->OnPredictedInput(&aInputs[m_aReplayInputSlots[Slot]]);
		m_pWorld->Tick();
		for(int Slot = 0; Slot < 2; ++Slot)
		{
			if(m_aReplayInputSlots[Slot] >= InputCount || !(InputMask & (1u << m_aReplayInputSlots[Slot])))
				continue;
			auto *pCharacter = m_pWorld->GetCharacterById(m_aIds[Slot]);
			if(!pCharacter)
				continue;
			if(TouchesRaceTile(*Collision(), *pCharacter, TILE_START))
				m_StartTick = m_pWorld->GameTick();
			if(TouchesRaceTile(*Collision(), *pCharacter, TILE_FINISH) && m_StartTick && !m_FinishTick)
			{
				m_FinishTick = m_pWorld->GameTick();
				m_ReplayFinishTicks = m_FinishTick - m_StartTick;
				char aMessage[128];
				const float Seconds = m_ReplayFinishTicks / 50.0f;
				str_format(aMessage, sizeof(aMessage), "TAS: Finished in %d minute(s) %5.2f second(s).", (int)Seconds / 60, std::fmod(Seconds, 60.0f));
				if(Record || Events)
					Message(aMessage);
			}
		}
		if(Record)
		{
			// Forward applies only the selected absolute input slot. Keep the
			// other tee's held input in the replay instead of recording an
			// unapplied editor buffer.
			auto aRecordedInputs = aInputs;
			for(int Slot = 0; Slot < 2; ++Slot)
			{
				const int InputSlot = m_aReplayInputSlots[Slot];
				if(InputSlot >= InputCount || !(InputMask & (1u << InputSlot)))
					if(const auto *pCharacter = m_pWorld->GetCharacterById(m_aIds[Slot]))
						aRecordedInputs[InputSlot] = pCharacter->DiagnosticSavedInput();
			}
			AppendFrame(aRecordedInputs);
		}
		if(Events)
			HandleWorldEvents();
		else
			m_pWorld->m_PredictedEvents.clear();
	}

	void CKrxTas::RestoreLiveInput()
	{
		if(!m_WasRecording)
			return;
		m_WasRecording = m_ForwardHeld = m_RewindHeld = false;
		const int Slot = g_Config.m_ClDummy;
		auto &Controls = GameClient()->m_Controls;
		auto &Input = Controls.m_aInputData[Slot];
		const auto Packet = NetworkInput();
		// Editor clicks and weapon wheel events must never become live edges.
		Input.m_Fire = Packet.m_Fire;
		Input.m_NextWeapon = Packet.m_NextWeapon;
		Input.m_PrevWeapon = Packet.m_PrevWeapon;
		Input.m_TargetX = Packet.m_TargetX;
		Input.m_TargetY = Packet.m_TargetY;
		Controls.m_aLastData[Slot] = Packet;
		Controls.m_aMousePos[Slot] = vec2(Input.m_TargetX, Input.m_TargetY);
	}

	bool CKrxTas::ProcessInput()
	{
		if(Client()->State() != IClient::STATE_ONLINE)
			return false;
		const int Slot = g_Config.m_ClDummy;
		auto &Controls = GameClient()->m_Controls;
		const bool Recording = g_Config.m_KrxRecordReplay != 0;
		if(Recording && g_Config.m_KrxLoadReplay)
		{
			Message("TAS: Can't load, still recording!", 2);
			g_Config.m_KrxLoadReplay = 0;
		}
		if(!Recording)
		{
			m_LastAutoSave = GameClient()->m_GameWorld.GameTick();
			m_NetworkBefore = Controls.m_aInputData[Slot];
			const int GameTick = Client()->PredGameTick(Slot);
			const bool NewTick = m_LastPlaybackGameTick != GameTick;
			const bool PlaybackRequested = g_Config.m_KrxLoadReplay != 0;
			Playback();
			auto &Input = Controls.m_aInputData[Slot];
			if(PlaybackRequested && !Input.m_TargetX && !Input.m_TargetY)
			{
				Input.m_TargetX = 1;
				Controls.m_aMousePos[Slot].x = 1.0f;
			}

			// Arm the next pass only after selecting this packet. A rejected
			// start (wrong position, empty replay or busy search) stays stopped.
			const bool Finished = m_PlaybackTick >= (int)m_Replay.m_aFrames[0].size();
			if(NewTick && g_Config.m_KrxTasAutoReplay && !m_Replay.m_aFrames[0].empty() &&
				(!PlaybackRequested || g_Config.m_KrxLoadReplay || Finished) && !GameClient()->m_Fent.Busy() &&
				(Finished || (g_Config.m_KrxTasAutoReplayFreeze && AutoReplayFrozen(GameClient(), GameClient()->m_aLocalIds[Slot]))))
			{
				m_LastPlaybackGameTick = GameTick;
				m_PlaybackTick = 0;
				g_Config.m_KrxLoadReplay = 1;
				if(g_Config.m_KrxTasAutoReplayKill)
					GameClient()->SendKill();
				Message("TAS: Auto replay restarting!");
			}
			return false;
		}
		g_Config.m_KrxTasAutoReplay = 0;
		// Save the existing recording before rewind, reset or the next input,
		// using live ticks even when the TAS world is paused.
		const int LiveTick = GameClient()->m_GameWorld.GameTick();
		if(LiveTick < m_LastAutoSave || !g_Config.m_KrxAutoSaveReplayEnabled || !m_pWorld || m_Replay.m_aFrames[0].empty())
			m_LastAutoSave = LiveTick;
		else if(LiveTick - m_LastAutoSave >= (int64_t)g_Config.m_KrxAutoSaveReplayInterval * 50)
		{
			m_LastAutoSave = LiveTick;
			char aName[64];
			str_timestamp(aName, sizeof(aName));
			SaveReplay(aName, true);
		}

		// SnapInput's recording branch mirrors the inactive dummy's input
		// before the TAS world receives both slots (23ed20 onwards).
		Controls.m_aInputData[!Slot] = GameClient()->m_DummyInput;
		if(g_Config.m_ClDummyHammer)
		{
			auto &Hammer = GameClient()->m_HammerInput;
			if(GameClient()->m_DummyFire % 25 != 0)
				++GameClient()->m_DummyFire;
			++GameClient()->m_DummyFire;
			Hammer.m_Fire = (Hammer.m_Fire + 1) | 1;
			Hammer.m_WantedWeapon = WEAPON_HAMMER + 1;
			if(!g_Config.m_ClDummyRestoreWeapon)
				GameClient()->m_DummyInput.m_WantedWeapon = WEAPON_HAMMER + 1;
			const auto *pSource = m_pWorld ? m_pWorld.get() : &GameClient()->m_PredictedWorld;
			auto *pMain = const_cast<CGameWorld *>(pSource)->GetCharacterById(GameClient()->m_aLocalIds[Slot]);
			auto *pDummy = const_cast<CGameWorld *>(pSource)->GetCharacterById(GameClient()->m_aLocalIds[!Slot]);
			if(pMain && pDummy)
			{
				const vec2 Aim = pMain->Core()->m_Pos - pDummy->Core()->m_Pos;
				Hammer.m_TargetX = (int)Aim.x;
				Hammer.m_TargetY = (int)Aim.y;
				Controls.m_aInputData[!Slot] = Hammer;
			}
		}
		if(!m_pWorld || m_Replay.m_aFrames[0].size() < 51 || g_Config.m_KrxTasRespawn)
		{
			m_aIds = {GameClient()->m_aLocalIds[0], GameClient()->m_aLocalIds[1]};
			m_aReplayInputSlots = {0, 1};
			if(!GameClient()->m_GameWorld.GetCharacterById(m_aIds[Slot]))
				return false;
			if(!m_WasRecording)
			{
				m_NetworkBefore = Controls.m_aInputData[Slot];
				const auto &Last = Controls.m_aLastData[Slot];
				const unsigned Fire = Last.m_Fire;
				m_NetworkBefore.m_Fire = (Fire + (Fire & 1U)) & INPUT_STATE_MASK;
				m_NetworkBefore.m_NextWeapon = Last.m_NextWeapon;
				m_NetworkBefore.m_PrevWeapon = Last.m_PrevWeapon;
			}
			if(!m_WasRecording && !g_Config.m_KrxTasRespawn)
				GameClient()->m_Chat.SendChat(0, "/showall 1");
			ClearReplay();
			// Both reset entry points pass prediction=true in the original.
			InitializeWorld(GameClient()->m_GameWorld, true);
			m_Replay.m_Map = Client()->ServerInfo().m_aMap;
			m_Replay.m_Author = g_Config.m_PlayerName;
			m_Replay.m_Description = g_Config.m_KrxReplayFileDescription;
			for(auto &Input : Controls.m_aInputData)
				Input.m_Direction = Input.m_Jump = Input.m_Hook = 0;
			m_aInputs = {Controls.m_aInputData[0], Controls.m_aInputData[1]};
			for(int I = 0; I < 50; ++I)
				Step(m_aInputs, true, false);
			g_Config.m_KrxTasPause = 0;
			g_Config.m_KrxTasRespawn = 0;
			m_WasRecording = true;
		}
		m_WasRecording = true;
		m_aInputs = {Controls.m_aInputData[0], Controls.m_aInputData[1]};
		// Copy Moves compares editor counters, not the frozen live packet.
		Controls.m_aLastData[Slot] = Controls.m_aInputData[Slot];
		// Manual and automatic Forward share the same step latch. The
		// automatic request consumes the flag even if the latch blocks it.
		auto TryForward = [&](int Ticks, bool Automatic) {
			if(!g_Config.m_KrxTasForward || !g_Config.m_KrxRecordReplay)
			{
				m_ForwardHeld = false;
				return;
			}
			if(Automatic)
				g_Config.m_KrxTasForward = 0;
			if(m_ForwardHeld && g_Config.m_KrxTickControlStep)
				return;
			m_ForwardHeld = true;
			Forward(Ticks);
		};
		TryForward(g_Config.m_KrxTickControlTicks, false);
		if(g_Config.m_KrxTasAutoForward && !g_Config.m_KrxTasRewind && g_Config.m_KrxRecordReplay)
		{
			auto *pCharacter = m_pWorld->GetCharacterById(GameClient()->m_aLocalIds[Slot]);
			if(pCharacter && pCharacter->m_FreezeTime > 0)
			{
				CGameWorld Probe;
				Probe.CopyWorldIsolated(m_pWorld.get());
				const int MaxTicks = pCharacter->m_FreezeTime;
				int Ticks = 0;
				for(int I = 0; I < MaxTicks; ++I)
				{
					auto *pProbe = Probe.GetCharacterById(GameClient()->m_aLocalIds[Slot]);
					if(!pProbe)
						break;
					pProbe->OnDirectInput(&m_aInputs[Slot]);
					pProbe->OnPredictedInput(&m_aInputs[Slot]);
					Probe.Tick();
					pProbe = Probe.GetCharacterById(GameClient()->m_aLocalIds[Slot]);
					if(!pProbe)
						break;
					if(pProbe->m_FreezeTime < 1 && !pProbe->Core()->m_IsInFreeze)
					{
						Ticks = I;
						break;
					}
				}
				g_Config.m_KrxTasForward = 1;
				TryForward(Ticks, true);
			}
		}
		if(g_Config.m_KrxTasRewind && (!m_RewindHeld || !g_Config.m_KrxTickControlStep))
			Rewind(g_Config.m_KrxTickControlTicks);
		m_RewindHeld = g_Config.m_KrxTasRewind != 0;
		AutoRewind();
		const int64_t Now = time_get_nanoseconds().count();
		const bool Due = g_Config.m_KrxTasTps == 50 || (Now - m_LastStep) / 1000000 >= (int)(1000.0f / g_Config.m_KrxTasTps);
		if(Due && !g_Config.m_KrxTasPause && !g_Config.m_KrxTasRewind && !g_Config.m_KrxTasForward)
		{
			Step(m_aInputs, true, true);
			m_LastStep = Now;
		}
		return true;
	}

	CNetObj_PlayerInput CKrxTas::NetworkInput() const
	{
		auto Input = m_NetworkBefore;
		Input.m_Direction = Input.m_Jump = Input.m_Hook = 0;
		return Input;
	}

	void CKrxTas::Rewind(int Ticks)
	{
		const int Count = (int)m_Replay.m_aFrames[0].size();
		if(!Active() || Ticks < 0 || Ticks >= Count || (size_t)Count > m_vWorlds.size())
			return;
		std::array<int, 2> aFire{};
		std::array<size_t, 2> aRemoved{};
		for(int Slot = 0; Slot < 2; ++Slot)
		{
			const size_t Length = m_Replay.m_aFrames[Slot].size();
			const size_t Remove = std::min(Length, (size_t)Ticks);
			if(Length > m_vWorlds.size() || m_aIds[Slot] < 0)
				continue;
			for(size_t I = 0; I < Remove; ++I)
			{
				const auto &pWorld = m_vWorlds[Length - 1 - I].m_pWorld;
				const auto *pCharacter = pWorld ? pWorld->GetCharacterById(m_aIds[Slot]) : nullptr;
				if(!pCharacter)
					break;
				aFire[Slot] = pCharacter->DiagnosticLatestInput().m_Fire;
				++aRemoved[Slot];
			}
		}
		if(aRemoved[0] != (size_t)Ticks)
			return;
		const auto &Snapshot = m_vWorlds[Count - Ticks - 1];
		m_pWorld->CopyWorldIsolated(Snapshot.m_pWorld.get());
		m_StartTick = Snapshot.m_StartTick;
		m_FinishTick = Snapshot.m_FinishTick;
		m_ReplayFinishTicks = Snapshot.m_FinishDuration;
		m_pPreviousWorld->CopyWorldIsolated(m_pWorld.get());
		m_vWorlds.resize(Count - Ticks);
		m_vSnapshotBytes.resize(Count - Ticks);
		if(Ticks > 0)
			ResetReplayFakeAim(m_Replay);
		for(int Slot = 0; Slot < 2; ++Slot)
			if(aRemoved[Slot])
			{
				auto &vFrames = m_Replay.m_aFrames[Slot];
				vFrames.resize(vFrames.size() - aRemoved[Slot]);
				const int InputSlot = m_aReplayInputSlots[Slot];
				GameClient()->m_Controls.m_aInputData[InputSlot].m_Fire = aFire[Slot];
				if(InputSlot != g_Config.m_ClDummy)
				{
					GameClient()->m_DummyInput.m_Fire = aFire[Slot];
					GameClient()->m_HammerInput.m_Fire = aFire[Slot];
				}
			}
		GameClient()->m_Aimbot.ResetTasAim();
		GameClient()->m_RescueBots.ResetTasAim();
		if(Ticks > 0)
			m_LastStep = time_get_nanoseconds().count();
		if(g_Config.m_KrxTickControlPause && Ticks > 0)
			g_Config.m_KrxTasPause = 1;
	}

	void CKrxTas::Forward(int Ticks)
	{
		if(!Active())
			return;
		for(int I = 0; I < Ticks && g_Config.m_KrxRecordReplay; ++I)
		{
			// Ultimate 355d30 simulates absolute slot zero during Forward.
			Step(m_aInputs, true, false, 1, 1);
			m_LastStep = time_get_nanoseconds().count();
		}
		if(g_Config.m_KrxTickControlPause && Ticks > 0)
			g_Config.m_KrxTasPause = 1;
	}

	void CKrxTas::AutoRewind()
	{
		if(!Active() || !g_Config.m_KrxTasAutoRewind || g_Config.m_KrxTasRewind || m_vWorlds.size() <= 10)
			return;
		const int Id = GameClient()->m_aLocalIds[g_Config.m_ClDummy];
		const auto *pCurrent = m_pWorld->GetCharacterById(Id);
		const auto *pPrevious = m_pPreviousWorld->GetCharacterById(Id);
		if(!pCurrent || !pPrevious ||
			(pCurrent->m_FreezeTime <= 0 && !pCurrent->Core()->m_IsInFreeze) ||
			pPrevious->m_FreezeTime != 0 || pPrevious->Core()->m_IsInFreeze)
			return;
		int BestLife = 0, BestRewind = 10;
		for(int Back = 4; Back < 10; ++Back)
			for(int Slot = 0; Slot < 2; ++Slot)
			{
				CGameWorld Probe;
				Probe.CopyWorldIsolated(m_vWorlds[m_vWorlds.size() - Back - 1].m_pWorld.get());
				auto *pInputCharacter = Probe.GetCharacterById(m_aIds[Slot]);
				if(!pInputCharacter)
					return;
				const auto Input = pInputCharacter->DiagnosticCurrentInput();
				// 2b6760 always simulates the active client, with either slot's
				// saved input. Safe is 9999; test after each of 21 physics ticks.
				int Life = 9999;
				for(int Tick = 0; Tick <= 20; ++Tick)
				{
					auto *pCharacter = Probe.GetCharacterById(Id);
					if(!pCharacter)
					{
						Life = -1;
						break;
					}
					pCharacter->OnDirectInput(&Input);
					++Probe.m_GameTick;
					pCharacter->OnPredictedInput(&Input);
					Probe.Tick();
					pCharacter = Probe.GetCharacterById(Id);
					if(!pCharacter || Frozen(pCharacter))
					{
						Life = Tick;
						break;
					}
				}
				if(Life > BestLife)
				{
					BestLife = Life;
					BestRewind = Back;
				}
			}
		Rewind(BestRewind);
	}

	void CKrxTas::Playback()
	{
		if(g_Config.m_KrxLoadReplay && GameClient()->m_Fent.Busy())
		{
			Message("FentBot: Still searching. Wait for Replay transferred to TAS, then start playback.");
			g_Config.m_KrxLoadReplay = 0;
		}
		if(!g_Config.m_KrxLoadReplay)
		{
			if(m_PlaybackWasActive)
				m_PlaybackTick = 0;
			m_PlaybackWasActive = false;
			return;
		}
		const auto &vMain = m_Replay.m_aFrames[0];
		if(vMain.empty())
		{
			Message("TAS: Empty replay.", 2);
			g_Config.m_KrxLoadReplay = 0;
			return;
		}
		const int GameTick = Client()->PredGameTick(g_Config.m_ClDummy);
		if(m_LastPlaybackGameTick == GameTick)
			return;
		m_LastPlaybackGameTick = GameTick;
		if(m_PlaybackTick == 0)
			for(int Slot = 0; Slot < 2; ++Slot)
				if(!m_Replay.m_aFrames[Slot].empty())
					if(auto *pCharacter = GameClient()->m_GameWorld.GetCharacterById(m_aIds[Slot]))
						if(pCharacter->Core()->m_Pos != m_Replay.m_aFrames[Slot][0].m_Position)
						{
							char aMessage[128];
							str_format(aMessage, sizeof(aMessage), "TAS: Go to proper position (distance = %2.f).", distance(pCharacter->Core()->m_Pos, m_Replay.m_aFrames[Slot][0].m_Position));
							Message(aMessage, 2);
							// Ultimate finishes the current dispatch before stopping.
							g_Config.m_KrxLoadReplay = 0;
						}
		++m_PlaybackTick;
		m_PlaybackWasActive = true;
		if(m_PlaybackTick >= (int)vMain.size())
		{
			Message("TAS: Finished replaying!");
			g_Config.m_KrxLoadReplay = 0;
			if(!g_Config.m_KrxTasAutoReplay)
				m_PlaybackTick = 0;
			return;
		}
		for(int Slot = 0; Slot < 2; ++Slot)
			if((size_t)m_PlaybackTick < m_Replay.m_aFrames[Slot].size())
			{
				const int InputSlot = m_aReplayInputSlots[Slot];
				GameClient()->m_Controls.m_aInputData[InputSlot] = m_Replay.m_aFrames[Slot][m_PlaybackTick].m_Input;
				if(InputSlot != g_Config.m_ClDummy)
					GameClient()->m_DummyInput = m_Replay.m_aFrames[Slot][m_PlaybackTick].m_Input;
			}
	}

	bool CKrxTas::MakePath(const char *pName, std::string &Path, bool Auto) const
	{
		if(!pName || !*pName || str_length(pName) > 240 || pName[0] == '/' || str_find(pName, "..") || str_find(pName, "\\") || str_find(pName, ":"))
			return false;
		Path = Auto ? "replays/auto/" : "replays/";
		Path += pName;
		if(!str_endswith(pName, ".tas") && !str_endswith(pName, ".json"))
			Path += ".tas";
		return true;
	}

	bool CKrxTas::SaveReplay(const char *pName, bool Auto, bool Overwrite)
	{
		std::string Path;
		if(!MakePath(pName, Path, Auto))
			return false;
		if(str_endswith(Path.c_str(), ".json"))
			Path = Path.substr(0, Path.size() - 5) + ".tas";
		if(!Auto && !Overwrite && Storage()->FileExists(Path.c_str(), IStorage::TYPE_SAVE) && m_OverwriteName != Path)
		{
			m_OverwriteName = Path;
			Message("TAS: Replay already exists. Save again to overwrite.");
			return false;
		}
		Storage()->CreateFolder("replays", IStorage::TYPE_SAVE);
		Storage()->CreateFolder("replays/auto", IStorage::TYPE_SAVE);
		m_Replay.m_Author = g_Config.m_PlayerName;
		std::string PreviousDescription;
		if(Auto)
		{
			PreviousDescription.swap(m_Replay.m_Description);
			m_Replay.m_Description = "Auto saved by " + m_Replay.m_Author + " for map: " + Client()->ServerInfo().m_aMap + " at " + m_aRecordingStamp + ".";
		}
		else
			m_Replay.m_Description = g_Config.m_KrxReplayFileDescription;
		char aDate[64];
		str_timestamp_format(aDate, sizeof(aDate), "%d.%m %H:%M");
		m_Replay.m_Date = aDate;
		std::vector<unsigned char> vData;
		std::string Error;
		const bool Encoded = EncodeReplay(m_Replay, vData, Error);
		if(Auto)
			PreviousDescription.swap(m_Replay.m_Description);
		if(!Encoded)
		{
			Message(Error.c_str());
			return false;
		}
		const std::string Temporary = Path + ".tmp";
		IOHANDLE File = Storage()->OpenFile(Temporary.c_str(), IOFLAG_WRITE, IStorage::TYPE_SAVE);
		if(!File)
			return false;
		const bool Wrote = io_write(File, vData.data(), vData.size()) == vData.size();
		const bool Closed = io_close(File) == 0;
		if(!Wrote || !Closed || !Storage()->RenameFile(Temporary.c_str(), Path.c_str(), IStorage::TYPE_SAVE))
		{
			Storage()->RemoveFile(Temporary.c_str(), IStorage::TYPE_SAVE);
			Message("TAS: Couldn't save replay to file.");
			return false;
		}
		m_OverwriteName.clear();
		Message("TAS: Successfully saved replay to file.");
		RefreshFiles();
		return true;
	}

	bool CKrxTas::LoadReplay(const char *pName)
	{
		std::string Path;
		if(!MakePath(pName, Path, false))
			return false;
		IOHANDLE File = Storage()->OpenFile(Path.c_str(), IOFLAG_READ, IStorage::TYPE_ALL);
		if(!File)
		{
			Message("TAS: Replay file doesn't exist.");
			return false;
		}
		const auto Size = io_length(File);
		if(Size < 5 || Size > 128 * 1024 * 1024)
		{
			io_close(File);
			Message("TAS: Replay file is corrupted or too small.");
			return false;
		}
		std::vector<unsigned char> vData(Size);
		const bool Read = io_read(File, vData.data(), vData.size()) == vData.size();
		io_close(File);
		CReplay Loaded;
		std::string Error;
		const bool Decoded = Read && (str_endswith(Path.c_str(), ".json") ? DecodeReplayJson(std::string_view((const char *)vData.data(), vData.size()), Loaded, Error) : DecodeReplay(vData, Loaded, Error));
		if(!Decoded)
		{
			Message(Error.empty() ? "TAS: Couldn't read file." : Error.c_str());
			return false;
		}
		// Validate and rebuild snapshots from the same source as 2f2cf0. An
		// offline browser can load data, but cannot reuse a previous TAS world.
		CGameWorld Source;
		const bool Online = Client()->State() == IClient::STATE_ONLINE;
		if(Online)
			Source.CopyWorldIsolated(Active() ? m_pWorld.get() : &GameClient()->m_GameWorld);
		ClearReplay();
		m_Replay = std::move(Loaded);
		m_pWorld.reset();
		m_pPreviousWorld.reset();
		m_pInitialWorld.reset();
		// Two-track saves use absolute slots even when the dummy is selected.
		const int ActiveSlot = m_Replay.m_aFrames[1].empty() && GameClient()->m_aLocalIds[1] >= 0 ? g_Config.m_ClDummy : 0;
		m_aReplayInputSlots = {ActiveSlot, !ActiveSlot};
		m_aIds = {GameClient()->m_aLocalIds[ActiveSlot], GameClient()->m_aLocalIds[!ActiveSlot]};
		str_copy(g_Config.m_KrxReplayFileDescription, m_Replay.m_Description.c_str());
		Message("TAS: Successfully loaded replay from file.");
		if(Online && !m_Replay.m_aFrames[0].empty())
		{
			InitializeWorld(Source, true);
			bool Valid = m_pWorld->GetCharacterById(m_aIds[0]) != nullptr;
			const int Tracks = m_pWorld->GetCharacterById(m_aIds[1]) ? 2 : 1;
			bool SnapshotLimit = false;
			for(size_t I = 0; Valid && I < m_Replay.m_aFrames[0].size(); ++I)
			{
				std::array<CNetObj_PlayerInput, 2> aInputs{};
				unsigned InputMask = 0;
				for(int Slot = 0; Slot < Tracks; ++Slot)
					if(I < m_Replay.m_aFrames[Slot].size())
					{
						aInputs[m_aReplayInputSlots[Slot]] = m_Replay.m_aFrames[Slot][I].m_Input;
						InputMask |= 1u << m_aReplayInputSlots[Slot];
					}
				Step(aInputs, false, false, 2, InputMask);
				for(int Slot = 0; Slot < Tracks; ++Slot)
					if(I < m_Replay.m_aFrames[Slot].size())
					{
						const auto *pCharacter = m_pWorld->GetCharacterById(m_aIds[Slot]);
						if(!pCharacter || pCharacter->Core()->m_Pos != m_Replay.m_aFrames[Slot][I].m_Position)
							Valid = false;
					}
				if(!HasSnapshotRoom())
				{
					SnapshotLimit = true;
					break;
				}
				StoreSnapshot();
			}
			if(Valid && !SnapshotLimit)
			{
				g_Config.m_KrxTasPause = 1;
			}
			else
			{
				ClearSnapshots();
				m_pWorld.reset();
				m_pPreviousWorld.reset();
				m_pInitialWorld.reset();
				m_StartTick = m_FinishTick = m_ReplayFinishTicks = 0;
				Message(SnapshotLimit ? "TAS: Replay loaded without rewind snapshots (memory limit)." : "TAS: Couldn't validate run information (invalid run).");
			}
		}
		return true;
	}

	bool CKrxTas::DeleteReplay(const char *pName)
	{
		std::string Path;
		if(!MakePath(pName, Path, false))
			return false;
		const bool Removed = Storage()->RemoveFile(Path.c_str(), IStorage::TYPE_SAVE);
		RefreshFiles();
		return Removed;
	}

	void CKrxTas::RefreshFiles()
	{
		m_vReplayFiles.clear();
		struct CScan
		{
			IStorage *m_pStorage;
			std::vector<std::string> *m_pFiles;
			std::string m_Path;
			int m_Depth;
			static int Callback(const char *pName, int IsDir, int Type, void *pUser)
			{
				auto &Scan = *static_cast<CScan *>(pUser);
				if(pName[0] == '.')
					return 0;
				const std::string Name = Scan.m_Path.empty() ? pName : Scan.m_Path + "/" + pName;
				if(IsDir && Scan.m_Depth < 16)
				{
					CScan Child{Scan.m_pStorage, Scan.m_pFiles, Name, Scan.m_Depth + 1};
					Scan.m_pStorage->ListDirectory(Type, ("replays/" + Name).c_str(), Callback, &Child);
				}
				else if(!IsDir && (str_endswith(pName, ".tas") || str_endswith(pName, ".json")))
					Scan.m_pFiles->push_back(Name);
				return 0;
			}
		} Scan{Storage(), &m_vReplayFiles, "", 0};
		Storage()->ListDirectory(IStorage::TYPE_ALL, "replays", CScan::Callback, &Scan);
		std::sort(m_vReplayFiles.begin(), m_vReplayFiles.end());
		m_vReplayFiles.erase(std::unique(m_vReplayFiles.begin(), m_vReplayFiles.end()), m_vReplayFiles.end());
	}

	bool CKrxTas::ValidateReplay()
	{
		if(m_Replay.m_aFrames[0].empty())
			return false;
		CGameWorld Probe;
		// A loaded world already includes the last frame. Validate from the pre-input snapshot.
		const CGameWorld *pCurrent = m_pInitialWorld ? m_pInitialWorld.get() : m_pWorld.get();
		if(!pCurrent)
		{
			Probe.CopyWorldIsolated(&GameClient()->m_GameWorld);
			SetTasPredictionFlags(Probe);
			pCurrent = &Probe;
		}
		const bool Valid = ValidateReplayPositions(m_Replay, *pCurrent, m_aIds);
		Message(Valid ? "TAS: Valid run!" : "TAS: Invalid run!", Valid ? 0 : 2);
		return Valid;
	}

	int CKrxTas::GetReplayTime()
	{
		CGameWorld Probe;
		Probe.CopyWorldIsolated(&GameClient()->m_GameWorld);
		SetTasPredictionFlags(Probe);
		int Start = 0;
		std::optional<int> FinishTicks;
		for(size_t I = 0; I < m_Replay.m_aFrames[0].size(); ++I)
		{
			for(int Slot = 0; Slot < 2; ++Slot)
				if(I < m_Replay.m_aFrames[Slot].size())
					if(auto *pCharacter = Probe.GetCharacterById(m_aIds[Slot]))
						pCharacter->OnDirectInput(&m_Replay.m_aFrames[Slot][I].m_Input);
			++Probe.m_GameTick;
			for(int Slot = 0; Slot < 2; ++Slot)
				if(I < m_Replay.m_aFrames[Slot].size())
					if(auto *pCharacter = Probe.GetCharacterById(m_aIds[Slot]))
						pCharacter->OnPredictedInput(&m_Replay.m_aFrames[Slot][I].m_Input);
			Probe.Tick();
			for(int Slot = 0; Slot < 2; ++Slot)
				if(I < m_Replay.m_aFrames[Slot].size())
					if(auto *pCharacter = Probe.GetCharacterById(m_aIds[Slot]))
					{
						if(TouchesRaceTile(*Collision(), *pCharacter, TILE_START))
							Start = Probe.GameTick();
						if(TouchesRaceTile(*Collision(), *pCharacter, TILE_FINISH) && Start && !FinishTicks)
							FinishTicks = Probe.GameTick() - Start;
					}
		}
		const int Ticks = FinishTicks.value_or(0);
		// 2f24b0 writes the last measured race time only for a completed run.
		// Replay metadata Finish Time is populated separately by 2f2cf0.
		if(Ticks)
			m_LastReplayTimeTicks = Ticks;
		return Ticks;
	}

	void CKrxTas::ConvertLegacyReplays()
	{
		// Original legacy conversion is a background task, like vault decode.
		// Keep file parsing and zlib work out of the menu/render thread.
		if(m_ConversionFuture.valid())
			return;
		RefreshFiles();
		m_ConversionCancel.store(false);
		auto *pStorage = Storage();
		m_ConversionFuture = std::async(std::launch::async, [this, pStorage, vFiles = m_vReplayFiles] {
			int Converted = 0;
			for(const auto &Name : vFiles)
			{
				if(m_ConversionCancel.load())
					break;
				if(!str_endswith(Name.c_str(), ".json"))
					continue;
				std::string Source;
				if(!MakePath(Name.c_str(), Source, false))
					continue;
				const std::string Target = Source.substr(0, Source.size() - 5) + ".tas";
				if(pStorage->FileExists(Target.c_str(), IStorage::TYPE_ALL))
					continue;
				std::unique_ptr<char, decltype(&free)> pJson(pStorage->ReadFileStr(Source.c_str(), IStorage::TYPE_ALL), free);
				if(!pJson)
					continue;
				const std::string_view Text(pJson.get());
				CReplay Replay;
				std::string Error;
				std::vector<unsigned char> vData;
				// 34e3f0 compresses the original bytes. Validate separately so
				// unknown metadata and the original numeric precision survive.
				if(!DecodeReplayJson(Text, Replay, Error) || !EncodeReplayJson(Text, vData, Error))
					continue;
				const std::string Backup = "replays_backup/" + Name;
				SHA256_DIGEST Digest;
				if(!SaveNewReplayFile(pStorage, Backup, Text.data(), (unsigned)Text.size()) &&
					(!pStorage->CalculateHashes(Backup.c_str(), IStorage::TYPE_SAVE, &Digest) || Digest != sha256(Text.data(), Text.size())))
				{
					log_error("tas", "Could not preserve original replay '%s' in backup", Name.c_str());
					continue;
				}
				if(SaveNewReplayFile(pStorage, Target, vData.data(), (unsigned)vData.size()))
					++Converted;
				else
					log_error("tas", "Could not create converted replay '%s'", Target.c_str());
			}
			return Converted;
		});
	}

	void CKrxTas::UpdateLegacyConversion()
	{
		if(!m_ConversionFuture.valid() || m_ConversionFuture.wait_for(std::chrono::seconds(0)) != std::future_status::ready)
			return;
		const int Converted = m_ConversionFuture.get();
		RefreshFiles();
		char aMessage[128];
		str_format(aMessage, sizeof(aMessage), "TAS: Converted %d replays to new format.", Converted);
		Message(aMessage);
	}

	void CKrxTas::StopConversionWorker()
	{
		m_ConversionCancel.store(true);
		if(m_ConversionFuture.valid())
			m_ConversionFuture.get();
	}

	void CKrxTas::AnalyzeReplay()
	{
		g_Config.m_KrxTasAnalyzerAnalyze = 0;
		if(m_AnalysisFuture.valid())
			return;
		if(m_Replay.m_aFrames[0].empty())
		{
			Message("Load or record a replay before analyzing stability.");
			return;
		}
		auto pInitial = std::make_unique<CGameWorld>();
		int Id = m_aIds[0];
		if(!m_vWorlds.empty() && m_vWorlds.front().m_pWorld)
			pInitial->CopyWorldIsolated(m_vWorlds.front().m_pWorld.get());
		else
		{
			// A replay loaded without runtime snapshots can initialize from the
			// current TAS/live world. Keep this pre-input snapshot private: the
			// analyzer must not replace the recording or advance the live world.
			const int Slot = g_Config.m_ClDummy;
			const std::array<int, 2> aIds = m_aIds[0] >= 0 ? m_aIds : std::array<int, 2>{GameClient()->m_aLocalIds[Slot], GameClient()->m_aLocalIds[!Slot]};
			if(Client()->State() != IClient::STATE_ONLINE ||
				!PrepareReplayAnalysisWorld(m_Replay, Active() ? *m_pWorld : GameClient()->m_GameWorld, aIds, *pInitial))
			{
				Message("Replay analysis needs an online world containing each recorded tee.");
				return;
			}
			Id = aIds[0];
		}
		auto pCollision = pInitial->Collision()->CreateIsolatedCopy();
		pInitial->RebindCollision(pCollision.get());
		std::array<CTuningParams, 256> aTuning;
		std::copy_n(pInitial->TuningList(), aTuning.size(), aTuning.begin());
		const float Speed = g_Config.m_KrxTasAnalyzerSpeed / 100.0f;
		char aMessage[160];
		str_format(aMessage, sizeof(aMessage), "Analyzing stability for reference TAS recorded at speed %.2f...", Speed);
		Message(aMessage);
		m_AnalysisCancel.store(false);
		m_AnalysisFuture = std::async(std::launch::async,
			[this, Replay = m_Replay, Id, Speed, aTuning, pCollision = std::move(pCollision), pInitial = std::move(pInitial), pEngine = GameClient()->KrxEngine()]() mutable {
				pInitial->RebindTuning(aTuning.data());
				return AnalyzeReplayStability(Replay, *pInitial, Id, Speed, &m_AnalysisCancel, pEngine);
			});
	}

	void CKrxTas::UpdateAnalysis()
	{
		if(!m_AnalysisFuture.valid() || m_AnalysisFuture.wait_for(std::chrono::seconds(0)) != std::future_status::ready)
			return;
		const auto Result = m_AnalysisFuture.get();
		if(Result.m_Cancelled)
			return;
		if(!Result.m_Error.empty())
		{
			Message(Result.m_Error.c_str());
			return;
		}
		for(const auto &Range : Result.m_vRanges)
		{
			char aMessage[128];
			str_format(aMessage, sizeof(aMessage), "> Stable range found: [%.2f] - [%.2f]", Range.m_Min, Range.m_Max);
			Message(aMessage);
		}
		Message("Analysis complete.");
	}

	void CKrxTas::StopAnalysisWorker()
	{
		m_AnalysisCancel.store(true);
		if(m_AnalysisFuture.valid())
			m_AnalysisFuture.get();
	}

	void CKrxTas::PrepareForFent()
	{
		ClearReplay();
		m_aIds = {GameClient()->m_aLocalIds[0], GameClient()->m_aLocalIds[1]};
		m_aReplayInputSlots = {0, 1};
		InitializeWorld(GameClient()->m_GameWorld, true);
		m_Replay.m_Map = Client()->ServerInfo().m_aMap;
		m_Replay.m_Author = g_Config.m_PlayerName;
		auto &Controls = GameClient()->m_Controls;
		for(auto &Input : Controls.m_aInputData)
			Input.m_Direction = Input.m_Jump = Input.m_Hook = 0;
		m_aInputs = {Controls.m_aInputData[0], Controls.m_aInputData[1]};
		for(int I = 0; I < 50; ++I)
			Step(m_aInputs, true, false);
	}

	void CKrxTas::ImportInputs(const CGameWorld &Initial, int Id, const std::vector<CNetObj_PlayerInput> &vInputs)
	{
		if(vInputs.empty())
		{
			ClearReplay();
			Message("FentBot: No replay found. Choose a reachable goal and try again.");
			return;
		}
		// 2d9b00 appends to the 50-frame prefix, always into replay_local,
		// even when the active character is the dummy. Preserve that ordering.
		m_pWorld->CopyWorldIsolated(&Initial);
		std::vector<CNetObj_PlayerInput> vAllInputs;
		vAllInputs.reserve(vInputs.size() + 1);
		vAllInputs.push_back(GameClient()->m_Controls.m_aInputData[g_Config.m_ClDummy]);
		vAllInputs.insert(vAllInputs.end(), vInputs.begin(), vInputs.end());
		for(const auto &Input : vAllInputs)
		{
			if(!HasSnapshotRoom())
			{
				Message("FentBot: Replay transfer reached the snapshot memory limit.");
				break;
			}
			m_pPreviousWorld->CopyWorldIsolated(m_pWorld.get());
			auto *pCharacter = m_pWorld->GetCharacterById(Id);
			if(!pCharacter)
				break;
			pCharacter->OnDirectInput(&Input);
			++m_pWorld->m_GameTick;
			pCharacter->OnPredictedInput(&Input);
			m_pWorld->Tick();
			pCharacter = m_pWorld->GetCharacterById(Id);
			if(!pCharacter)
				break;
			m_Replay.m_aFrames[0].push_back({Input, pCharacter->Core()->m_Pos});
			StoreSnapshot();
		}
		char aMessage[160];
		str_format(aMessage, sizeof(aMessage), "FentBot: Replay transferred to TAS (%d frames). Ready for playback.", (int)m_Replay.m_aFrames[0].size());
		Message(aMessage);
	}
}
