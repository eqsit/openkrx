#include "replay_fake_aim.h"
#include "worker_pool.h"

#include <engine/shared/config.h>

#include <game/client/prediction/entities/character.h>
#include <game/client/prediction/gameworld.h>
#include <game/collision.h>

#include <array>
#include <cmath>
#include <optional>
#include <random>

namespace OpenKrx
{
	namespace
	{
		bool WillFire(const CCharacter &Character, const CNetObj_PlayerInput &Input)
		{
			const auto &Core = *Character.Core();
			const int Weapon = Core.m_ActiveWeapon;
			if(Weapon < 0 || Weapon >= NUM_WEAPONS || !Core.m_aWeapons[Weapon].m_Ammo || Character.m_FreezeTime || Character.DiagnosticReloadTimer() ||
				(!g_Config.m_SvDeepfly && Weapon == WEAPON_HAMMER && Core.m_DeepFrozen))
				return false;
			const bool FullAuto = Weapon == WEAPON_SHOTGUN || Weapon == WEAPON_GRENADE || Weapon == WEAPON_LASER ||
					      (Weapon == WEAPON_GUN && Core.m_Jetpack) || Character.m_FrozenLastTick;
			return (FullAuto && (Input.m_Fire & 1)) || CountInput(Character.DiagnosticLatestInput().m_Fire, Input.m_Fire).m_Presses;
		}
		vec2 Aim(vec2 Value, float Radius)
		{
			const float Length = length(Value);
			if(Length == 0)
				return vec2(0, 0);
			return vec2((float)(int)(Value.x / Length * Radius), (float)(int)(Value.y / Length * Radius));
		}
		using CFrameEdits = std::array<std::optional<CNetObj_PlayerInput>, 2>;

		void Tick(CGameWorld &World, const std::array<int, 2> &aIds, const CReplay &Replay, size_t Frame, const CFrameEdits &aEdits = {})
		{
			for(int Slot = 0; Slot < 2; ++Slot)
				if(Frame < Replay.m_aFrames[Slot].size())
					if(auto *pCharacter = World.GetCharacterById(aIds[Slot]))
						pCharacter->OnDirectInput(aEdits[Slot] ? &*aEdits[Slot] : &Replay.m_aFrames[Slot][Frame].m_Input);
			++World.m_GameTick;
			for(int Slot = 0; Slot < 2; ++Slot)
				if(Frame < Replay.m_aFrames[Slot].size())
					if(auto *pCharacter = World.GetCharacterById(aIds[Slot]))
						pCharacter->OnPredictedInput(aEdits[Slot] ? &*aEdits[Slot] : &Replay.m_aFrames[Slot][Frame].m_Input);
			World.Tick();
			World.m_PredictedEvents.clear();
		}
		enum class EValidationScope
		{
			ALL_TRACKS,
			PLAYBACK,
		};

		bool ValidateSuffix(const CReplay &Replay, const CGameWorld &Initial, const std::array<int, 2> &aIds, size_t Begin, bool ReportMismatch = false, const CFrameEdits &aEdits = {}, CCollision *pCollision = nullptr, EValidationScope Scope = EValidationScope::ALL_TRACKS)
		{
			CGameWorld World;
			World.CopyWorldIsolated(&Initial);
			if(pCollision)
				World.RebindCollision(pCollision);
			World.m_WorldConfig.m_KrxPrediction = true;
			// Load and playback end with the main track. Edits must still
			// preserve every recorded position, including the dummy tail.
			const bool Playback = Scope == EValidationScope::PLAYBACK;
			const size_t End = Playback ? Replay.m_aFrames[0].size() : std::max(Replay.m_aFrames[0].size(), Replay.m_aFrames[1].size());
			const int Tracks = Playback && !World.GetCharacterById(aIds[1]) ? 1 : 2;
			for(size_t I = Begin; I < End; ++I)
			{
				Tick(World, aIds, Replay, I, I == Begin ? aEdits : CFrameEdits{});
				for(int Slot = 0; Slot < Tracks; ++Slot)
					if(I < Replay.m_aFrames[Slot].size())
					{
						const auto *pCharacter = World.GetCharacterById(aIds[Slot]);
						if(!pCharacter || pCharacter->Core()->m_Pos != Replay.m_aFrames[Slot][I].m_Position)
						{
							if(ReportMismatch && g_Config.m_AvoidDebug)
							{
								const vec2 Expected = Replay.m_aFrames[Slot][I].m_Position;
								const vec2 Actual = pCharacter ? pCharacter->Core()->m_Pos : vec2(0, 0);
								dbg_msg("tas-validate", "source mismatch frame=%zu slot=%d id=%d actual=%.6f,%.6f expected=%.6f,%.6f", I, Slot, aIds[Slot], Actual.x, Actual.y, Expected.x, Expected.y);
							}
							return false;
						}
					}
			}
			return true;
		}
	}

	bool ValidateReplayPositions(const CReplay &Replay, const CGameWorld &Initial, const std::array<int, 2> &aIds)
	{
		return !Replay.m_aFrames[0].empty() && ValidateSuffix(Replay, Initial, aIds, 0, true, {}, nullptr, EValidationScope::PLAYBACK);
	}

	bool RemoveReplayUselessMoves(CReplay &Replay, const CGameWorld &Initial, const std::array<int, 2> &aIds, IEngine *pEngine)
	{
		if(Replay.m_aFrames[0].empty() || !ValidateSuffix(Replay, Initial, aIds, 0))
			return false;

		CReplay Edited = Replay;
		for(int CNetObj_PlayerInput::*pField : {&CNetObj_PlayerInput::m_Hook, &CNetObj_PlayerInput::m_Jump})
		{
			CGameWorld World;
			World.CopyWorldIsolated(&Initial);
			World.m_WorldConfig.m_KrxPrediction = true;
			const size_t End = std::max(Edited.m_aFrames[0].size(), Edited.m_aFrames[1].size());
			for(size_t Frame = 0; Frame < End; ++Frame)
			{
				CFrameEdits aEdits;
				for(int Track = 0; Track < 2; ++Track)
				{
					const auto &vFrames = Edited.m_aFrames[Track];
					if(Frame < vFrames.size() && vFrames[Frame].m_Input.*pField != 0)
					{
						aEdits[Track] = vFrames[Frame].m_Input;
						(*aEdits[Track]).*pField = 0;
					}
				}

				if(aEdits[0] && aEdits[1] && pEngine && pEngine->JobThreadCount() > 1)
				{
					bool FirstOk = false;
					auto pFirstJob = std::make_shared<CWorkerTask>([&] {
						auto pCollision = World.Collision()->CreateSynchronousPredictionCopy();
						FirstOk = ValidateSuffix(Edited, World, aIds, Frame, false, {aEdits[0], std::nullopt}, pCollision.get());
					});
					auto FirstJob = pFirstJob->Result();
					pEngine->AddJob(pFirstJob);
					// Test the pair concurrently with Track 0. If Track 0
					// fails, validate Track 1 alone before committing it.
					auto pCollision = World.Collision()->CreateSynchronousPredictionCopy();
					const bool PairOk = ValidateSuffix(Edited, World, aIds, Frame, false, aEdits, pCollision.get());
					// Finish on this thread if the pool has not picked up the job.
					pFirstJob->RunInline();
					FirstJob.get();
					if(!FirstOk)
						aEdits[0].reset();
					if(!(FirstOk ? PairOk : ValidateSuffix(Edited, World, aIds, Frame, false, aEdits)))
						aEdits[1].reset();
				}
				else
				{
					if(aEdits[0] && !ValidateSuffix(Edited, World, aIds, Frame, false, {aEdits[0], std::nullopt}))
						aEdits[0].reset();
					if(aEdits[1] && !ValidateSuffix(Edited, World, aIds, Frame, false, aEdits))
						aEdits[1].reset();
				}
				for(int Track = 0; Track < 2; ++Track)
					if(aEdits[Track])
						Edited.m_aFrames[Track][Frame].m_Input = *aEdits[Track];
				Tick(World, aIds, Edited, Frame);
			}
		}
		ResetReplayFakeAim(Edited);
		Replay = std::move(Edited);
		return true;
	}

	void ResetReplayFakeAim(CReplay &Replay)
	{
		Replay.m_AimPrepared = false;
		for(auto &vFrames : Replay.m_aFrames)
			for(auto &Frame : vFrames)
				Frame.m_AimEditable = false;
	}

	bool AddReplayFakeAim(CReplay &Replay, const CGameWorld &Initial, const std::array<int, 2> &aIds, int Mode, float MouseRadius, IEngine *pEngine)
	{
		if(Replay.m_aFrames[0].empty())
			return false;
		if(!ValidateSuffix(Replay, Initial, aIds, 0, true))
			return false;
		// The native port retains atomic commit and isolated initial snapshots.
		CReplay Modified = Replay;
		CGameWorld World;
		World.CopyWorldIsolated(&Initial);
		World.m_WorldConfig.m_KrxPrediction = true;
		Tick(World, aIds, Modified, 0);
		std::unique_ptr<CCollision> pOtherCollision;
		// 3556e0 / 34fc40: Robot first collapses each safe aim change to the
		// previous frame's aim. A per-frame marker survives later mode changes.
		for(size_t I = 1; !Modified.m_AimPrepared && I < Modified.m_aFrames[0].size(); ++I)
		{
			CFrameEdits aEdits;
			for(int Slot = 0; Slot < 2; ++Slot)
			{
				if(I >= Modified.m_aFrames[Slot].size())
					continue;
				auto *pCharacter = World.GetCharacterById(aIds[Slot]);
				if(!pCharacter)
					return false;
				auto &Frame = Modified.m_aFrames[Slot][I];
				const auto &Previous = Modified.m_aFrames[Slot][I - 1].m_Input;
				if((Previous.m_Hook == 0 && Frame.m_Input.m_Hook == 1) || WillFire(*pCharacter, Frame.m_Input))
				{
					Frame.m_AimEditable = false;
					continue;
				}
				if(Frame.m_Input.m_TargetX == Previous.m_TargetX && Frame.m_Input.m_TargetY == Previous.m_TargetY)
					continue;
				aEdits[Slot] = Frame.m_Input;
				aEdits[Slot]->m_TargetX = Previous.m_TargetX;
				aEdits[Slot]->m_TargetY = Previous.m_TargetY;
			}
			if(aEdits[0] && aEdits[1])
			{
				// Both slots read the same replay. An independent result may
				// change when composed with the other slot, so check the pair.
				bool FirstOk = false;
				const auto First = [&] { FirstOk = ValidateSuffix(Modified, World, aIds, I, false, {aEdits[0], std::nullopt}, pOtherCollision.get()); };
				std::future<void> FirstJob;
				if(pEngine && pEngine->JobThreadCount() > 1)
				{
					if(!pOtherCollision)
						pOtherCollision = World.Collision()->CreateIsolatedCopy();
					FirstJob = CWorkerTask::Submit(pEngine, First);
				}
				else
					First();
				const bool SecondOk = ValidateSuffix(Modified, World, aIds, I, false, {std::nullopt, aEdits[1]});
				if(FirstJob.valid())
					FirstJob.get();
				if(!FirstOk)
					aEdits[0].reset();
				if(!SecondOk || (FirstOk && !ValidateSuffix(Modified, World, aIds, I, false, aEdits)))
					aEdits[1].reset();
			}
			else if((aEdits[0] || aEdits[1]) && !ValidateSuffix(Modified, World, aIds, I, false, aEdits))
				aEdits = {};
			for(int Slot = 0; Slot < 2; ++Slot)
				if(aEdits[Slot])
				{
					auto &Frame = Modified.m_aFrames[Slot][I];
					Frame.m_Input = *aEdits[Slot];
					Frame.m_AimEditable = true;
				}
			Tick(World, aIds, Modified, I);
		}
		Modified.m_AimPrepared = true;
		static float s_SpinAngle = 0;
		for(auto &vFrames : Modified.m_aFrames)
		{
			if(Mode == 1 || Mode == 2)
			{
				for(auto &Frame : vFrames)
					if(Frame.m_AimEditable)
					{
						float Angle;
						if(Mode == 1)
						{
							s_SpinAngle += .7861844f;
							if(s_SpinAngle < 0)
								s_SpinAngle += 2 * pi;
							else if(s_SpinAngle > 2 * pi)
								s_SpinAngle -= 2 * pi;
							Angle = s_SpinAngle;
						}
						else
						{
							std::mt19937 Random(std::random_device{}());
							Angle = (float)(Random() >> 8) * 0x1p-24f * 2 * pi;
						}
						const vec2 Value = Aim(direction(Angle), MouseRadius);
						Frame.m_Input.m_TargetX = (int)Value.x;
						Frame.m_Input.m_TargetY = (int)Value.y;
					}
			}
			else if(Mode == 3)
			{
				for(size_t I = 0; I < vFrames.size();)
				{
					if(!vFrames[I].m_AimEditable)
					{
						++I;
						continue;
					}
					const size_t Begin = I;
					while(I < vFrames.size() && vFrames[I].m_AimEditable)
						++I;
					if(Begin == 0 || I == vFrames.size())
						continue;
					const auto &Before = vFrames[Begin - 1].m_Input;
					const auto &After = vFrames[I].m_Input;
					for(size_t J = Begin; J < I; ++J)
					{
						const float Alpha = (float)(J - (Begin - 1)) / (float)(I - (Begin - 1));
						const vec2 Raw((float)(int)(((float)After.m_TargetX - Before.m_TargetX) * Alpha + Before.m_TargetX),
							(float)(int)(((float)After.m_TargetY - Before.m_TargetY) * Alpha + Before.m_TargetY));
						const vec2 Value = Aim(Raw, MouseRadius);
						vFrames[J].m_Input.m_TargetX = (int)Value.x;
						vFrames[J].m_Input.m_TargetY = (int)Value.y;
					}
				}
			}
		}
		if(!ValidateSuffix(Modified, Initial, aIds, 0))
			return false;
		Replay = std::move(Modified);
		return true;
	}
}
