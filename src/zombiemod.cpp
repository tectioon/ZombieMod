/**
 * =============================================================================
 * CS2Fixes
 * Copyright (C) 2023-2025 Source2ZE
 * =============================================================================
 *
 * This program is free software; you can redistribute it and/or modify it under
 * the terms of the GNU General Public License, version 3.0, as published by the
 * Free Software Foundation.
 *
 * This program is distributed in the hope that it will be useful, but WITHOUT
 * ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS
 * FOR A PARTICULAR PURPOSE.  See the GNU General Public License for more
 * details.
 *
 * You should have received a copy of the GNU General Public License along with
 * this program.  If not, see <http://www.gnu.org/licenses/>.
 */

#include "usermessages.pb.h"
#include "cstrike15_usermessages.pb.h"
#include "gameevents.pb.h"

#include "commands.h"
#include "common.h"
#include "ctimer.h"
#include "customio.h"
#include "engine/igameeventsystem.h"
#include "entity/cgamerules.h"
#include "entity/cparticlesystem.h"
#include "entity/cteam.h"
#include "entity/services.h"
#include "eventlistener.h"
#include "hud_manager.h"
#include "leader.h"
#include "networksystem/inetworkmessages.h"
#include "playermanager.h"
#include "recipientfilters.h"
#include "serversideclient.h"
#include "tier0/vprof.h"
#include "user_preferences.h"
#include "utils/entity.h"
#include "vendor/nlohmann/json.hpp"
#include "zombiemod.h"
#include <algorithm>
#include <fstream>
#include "sphereentity.h"

#include "tier0/memdbgon.h"

void ZM_Infect(CCSPlayerController* pAttackerController, CCSPlayerController* pVictimController, bool bDontBroadcast);
void ZM_Cure(CCSPlayerController* pTargetController);
void ZM_EndRound(int iTeamNum);
void ZM_FinishRound(int iTeamNum);
void ZM_SetupCTeams();
bool ZM_IsTeamAlive(int iTeamNum);

EZMRoundState g_ZMRoundState = EZMRoundState::ROUND_START;
static bool g_bRespawnEnabled = true;
static CHandle<CBaseEntity> g_hRespawnToggler;
static CHandle<CTeam> g_hTeamCT;
static CHandle<CTeam> g_hTeamT;

extern CZRPlayerClassManager* g_pZRPlayerClassManager;
extern ZRWeaponConfig* g_pZRWeaponConfig;
extern ZRHitgroupConfig* g_pZRHitgroupConfig;
extern std::vector<ZEPlayerHandle> g_MotherZombies;

CConVar<bool> g_cvarZMEnable("zm_enable", (FCVAR_REPLICATED | FCVAR_SPONLY | FCVAR_NOTIFY), "ZombieMod enabled or not.", false, ConVarZMEnableChange);
CConVar<CUtlString> g_cvarZMVersion("zm_version", (FCVAR_REPLICATED | FCVAR_SPONLY | FCVAR_NOTIFY), "ZombieMod version", "4.2.1");
CConVar<CUtlString> g_cvarZMHumanWinOverlayParticle("zm_human_win_overlay_particle", FCVAR_NONE, "Screenspace particle to display when human win", "");
CConVar<CUtlString> g_cvarZMZombieWinOverlayParticle("zm_zombie_win_overlay_particle", FCVAR_NONE, "Screenspace particle to display when zombie win", "");
CConVar<int> g_cvarZMInfectSpawnType("zm_infect_spawn_type", FCVAR_NONE, "Type of Mother Zombies Spawn [0 = MZ spawn where they stand, 1 = MZ get teleported back to spawn on being picked]", (int)EZMSpawnType::ZM_RESPAWN, true, 0, true, 1);
CConVar<bool> g_cvarZMInfectSpawnWarning("zm_infect_spawn_warning", FCVAR_NONE, "Whether to warn players of zombies spawning between humans", true);
// EconomyShopPlugin draws its own countdown / first infection card (RoundHud.cs) and turns this off
CConVar<bool> g_cvarZMInfectHudText("zm_infect_hud_text", FCVAR_NONE, "Whether to show the infection countdown and 'first infection has started' as centre text", true);
CConVar<float> g_cvarZMKnockbackScale("zm_knockback_scale", FCVAR_NONE, "Global knockback scale", 5.0f);
CConVar<float> g_cvarZMMoanInterval("zm_sounds_moan_interval", FCVAR_NONE, "How often in seconds should zombies moan", 30.0f, true, 0.0f, false, 0.0f);
CConVar<bool> g_cvarZMInfectShake("zm_infect_shake", FCVAR_NONE, "Whether to shake a player's view on infect", true);
CConVar<bool> g_cvarZMHumanNoblock("zm_human_noblock", FCVAR_NONE, "Whether humans pass through each other (zombies stay solid to humans and to each other)", true);
CConVar<bool> g_cvarZMHumanNoblockLayer("zm_human_noblock_layer", FCVAR_NONE, "Old interaction-layer humans noblock (did nothing in game; the bit is cleared while off)", false);
CConVar<int> g_cvarZMHumanNoblockMode("zm_human_noblock_mode", FCVAR_NONE, "Humans noblock ways, bit mask: 1 = mp_solid_teammates 0 during humans' movement, 2 = humans in collision group INTERACTIVE_DEBRIS (made humans non-solid to zombies too - don't use)", 1, true, 0, true, 3);
bool ZM_HumanNoblockMovement() { return g_cvarZMHumanNoblock.Get() && (g_cvarZMHumanNoblockMode.Get() & 1); }
CConVar<float> g_cvarZMInfectShakeAmplitude("zm_infect_shake_amp", FCVAR_NONE, "Amplitude of shaking effect", 15.0f, true, 0.0f, true, 16.0f);
CConVar<float> g_cvarZMInfectShakeFrequency("zm_infect_shake_frequency", FCVAR_NONE, "Frequency of shaking effect", 2.0f, true, 0.0f, false, 0.0f);
CConVar<float> g_cvarZMInfectShakeDuration("zm_infect_shake_duration", FCVAR_NONE, "Duration of shaking effect", 5.0f, true, 0.0f, false, 0.0f);
CConVar<int> g_cvarZMInfectSpawnMZRatio("zm_infect_spawn_mz_ratio", FCVAR_NONE, "Ratio of all Players to Mother Zombies to be spawned at round start", 7, true, 1, true, 64);
CConVar<int> g_cvarZMArmorPerHit("zm_armor_per_hit", FCVAR_NONE, "Armor a zombie's knife hit takes off a human instead of infecting them (0 = armor doesn't protect)", 50, true, 0, false, 0);
CConVar<CUtlString> g_cvarZMArmorHitSound("zm_armor_hit_sound", FCVAR_NONE, "Sound a human makes when a zombie's hit only takes armor", "frostg.vox.human.hurt");
CConVar<int> g_cvarZMInfectSpawnMinCount("zm_infect_spawn_mz_min_count", FCVAR_NONE, "Minimum amount of Mother Zombies to be spawned at round start", 1, true, 0, false, 0);
CConVar<int> g_cvarZMMZImmunityReduction("zm_mz_immunity_reduction", FCVAR_NONE, "How much mz immunity to reduce for each player per round (0-100)", 20, true, 0, true, 100);
CConVar<float> g_cvarZMRespawnDelay("zm_respawn_delay", FCVAR_NONE, "Time before a zombie is automatically respawned, -1 disables this. Note that maps can still manually respawn at any time", 5.0f, true, -1.0f, false, 0.0f);
CConVar<int> g_cvarZMInfectSpawnTimeMin("zm_infect_spawn_time_min", FCVAR_NONE, "Minimum time in which Mother Zombies should be picked, after round start", 15, true, 0, false, 0);
CConVar<int> g_cvarZMInfectSpawnTimeMax("zm_infect_spawn_time_max", FCVAR_NONE, "Maximum time in which Mother Zombies should be picked, after round start", 15, true, 1, false, 0);
CConVar<int> g_cvarZMGroanChance("zm_sounds_groan_chance", FCVAR_NONE, "How likely should a zombie groan whenever they take damage (1 / N)", 5, true, 1, false, 0);
CConVar<bool> g_cvarZMNapalmGrenades("zm_napalm_enable", FCVAR_NONE, "Whether to use napalm grenades", true);
CConVar<float> g_cvarZMNapalmDuration("zm_napalm_burn_duration", FCVAR_NONE, "How long in seconds should zombies burn from napalm grenades", 5.0f, true, 0.0f, false, 0.0f);
CConVar<float> g_cvarZMNapalmFullDamage("zm_napalm_full_damage", FCVAR_NONE, "The amount of damage needed to apply full burn duration for napalm grenades (max grenade damage is 99)", 50.0f, true, 0.0f, true, 99.0f);
CConVar<float> g_cvarZMDamageCashScale("zm_damage_cash_scale", FCVAR_NONE, "Multiplier on cash given when damaging zombies (0.0 = disabled)", 0.0f, true, 0.0f, false, 100.0f);
CConVar<int> g_cvarZMDefaultWinnerTeam("zm_default_winner_team", FCVAR_NONE, "Which team wins when time ran out [1 = Draw, 2 = Zombies, 3 = Humans]", CS_TEAM_SPECTATOR, true, 1, true, 3);
CConVar<bool> g_cvarZMZteleHuman("zm_ztele_allow_humans", FCVAR_NONE, "Whether to allow humans to use zmtele", false);
CConVar<bool> g_cvarZMZteleZombie("zm_ztele_allow_zombies", FCVAR_NONE, "Whether to allow zombies to use zmtele", false);
CConVar<float> g_cvarZMMaxZteleDistance("zm_ztele_max_distance", FCVAR_NONE, "Maximum distance players are allowed to move after starting ztele", 150.0f, true, 0.0f, false, 0.0f);
CConVar<bool> g_cvarZMTeleHumanAfter("zm_ztele_human_after", FCVAR_NONE, "Allow humans to use ZTele after the mother zombie has spawned. 0 means always allowed.", true);
CConVar<bool> g_cvarZMTeleHumanBefore("zm_ztele_human_before", FCVAR_NONE, "Allow humans to use ZTele before the mother zombie has spawned.", true);
CConVar<float> g_cvarZMTeleDelayZombie("zm_ztele_delay_zombie", FCVAR_NONE, "Time between using ZTele command and teleportation for zombies. [Dependency: zm_ztele_allow_zombies]", 3.0f, true, 1.0f, true, 100.0f);
CConVar<float> g_cvarZMTeleDelayHuman("zm_ztele_delay_human", FCVAR_NONE, "Time between using ZTele command and teleportation for humans. [Dependency: zm_ztele_allow_humans & zm_ztele_human_(before)/(after)]", 3.0f, true, 1.0f, true, 100.0f);
CConVar<int> g_cvarZMTeleMaxZombie("zm_ztele_max_zombie", FCVAR_NONE, "Max number of times a zombie is allowed to use ZTele per round. [Dependency: zm_ztele_allow_zombies]", 3, true, 0, true, 30);
CConVar<int> g_cvarZMTeleMaxHuman("zm_ztele_max_human", FCVAR_NONE, "Max number of times a human is allowed to use ZTele per round. [Dependency: zm_ztele_allow_humans & zm_ztele_human_(before)/(after)]", 1, true, 0, true, 30);
CConVar<bool> g_cvarZMInfiniteAmmo("zm_infinite_ammo", FCVAR_NONE, "Whether or not ammo gets set to 999 in the mag after first reload.", false);
CConVar<int> g_cvarZMInfiniteAmmoTotal("zm_infinite_ammo_total", FCVAR_NONE, "The total amount of actual bullets to count as 'infinite'.", 9999, true, 999, true, 99999);
CConVar<bool> g_cvarZMUserPresToFile("zm_user_prefs_to_file", FCVAR_NONE, "Whether to save user prefs to a file if cs2f_user_prefs_api is not set [Folder on server needs to be read/writeable by the game and is game/csgo/addons/cs2fixes/data]", true);

CConVar<bool> g_cvarZMRunWithBots("zm_run_with_bots", FCVAR_NONE, "When true, the server will end rounds as normal when only bots exist in the server.", false);

CConVar<bool> g_cvarZMFreezeGrenades("zm_freeze_grenades", FCVAR_NONE, "When enabled, decoy grenades freeze people in the freeze radius.", false);
CConVar<int> g_cvarZMFreezeRadius("zm_freeze_radius", FCVAR_NONE, "When freeze grenades are enabled, what radius to freeze zombies.", 200, true, 1, true, 1000);
CConVar<float> g_cvarZMFreezeTime("zm_freeze_time", FCVAR_NONE, "When freeze grenades are enabled, how long to freeze them.", 4.0f, true, 1.0f, true, 60.0f);
CConVar<bool> g_cvarZMFreezeLaser("zm_freeze_laser_radius", FCVAR_NONE, "When freeze grenades are enabled, whether or not to show the laser around the radius.", true);
CConVar<bool> g_cvarZMInfectCountdown("zm_infect_countdown", FCVAR_NONE, "When enabled, displays a message every 5 sections showing remaining time before initial infection.", true);
// Read-only signal for other plugins (e.g. EconomyShopPlugin's countdown sounds): seconds
// remaining until first infection this round, updated once per second by ZM_StartInitialCountdown,
// -1 once infection has happened or no countdown is currently running.
CConVar<int> g_cvarZMInfectCountdownSeconds("zm_infect_countdown_seconds", FCVAR_NONE, "Internal: seconds remaining until first infection this round, -1 if not counting down.", -1);

CConVar<int> g_cvarZMInfectSpawnMinCountReq("zm_infect_min_count_req", FCVAR_NONE, "Minimum amount of Players required to spawn Mother Zombies at round start", 2, true, 0, false, 0);

static constexpr const char* ZM_BARE_HANDS_MODEL = "weapons/models/frostg/zm_bare_hands/zm_bare_hands.vmdl";

void ZM_Precache(IEntityResourceManifest* pResourceManifest)
{
	g_pZRPlayerClassManager->LoadPlayerClass(EZRGameMode::GAMEMODE_ZM);
	g_pZRPlayerClassManager->PrecacheModels(pResourceManifest);

	pResourceManifest->AddResource(g_cvarZMHumanWinOverlayParticle.Get().String());
	pResourceManifest->AddResource(g_cvarZMZombieWinOverlayParticle.Get().String());

	pResourceManifest->AddResource("soundevents/soundevents_zr.vsndevts");

	// The zombies' invisible knife (see ZM_MakeBareHands)
	pResourceManifest->AddResource(ZM_BARE_HANDS_MODEL);

	// ZMBIO ASSETS freeze grenade ice cube, shown on frozen zombies (see ZM_DecoyExploded)
	pResourceManifest->AddResource("weapons/models/net4all/freeze_grenade/ice_cube/ice_cube.vmdl");

	// Freeze grenade replacement model for weapon_decoy, set on the thrown decoy_projectile via
	// zm_set_entity_model (EconomyShopPlugin). Already referenced by weapons.vdata's
	// m_szWorldModel too, but precache explicitly here in case that alone isn't enough for a
	// SetModel call on an already-live entity at throw time.
	pResourceManifest->AddResource("weapons/models/freeze_grenade/freeze_grenade.vmdl");

	// Ethereal Rifle reskin for weapon_ak47 (EconomyShopPlugin's BuyEtherealRifle), set via
	// zm_set_entity_model on the live weapon entity right after GiveNamedItem - same "not
	// automatically precached just by being SetModel'd onto a live entity" gotcha as the freeze
	// grenade above. From the ZMBIO ASSETS Workshop addon (cross-pack reference, not this server's
	// own frostg addon).
	pResourceManifest->AddResource("weapons/models/rif_ethereal/v_ethereal_new.vmdl");

	// Freeze grenade explosion effect (see ZM_TriggerFreezeExplosion) - the compiled particle
	// already references explosion_freeze_distort/flakes/trails.vpcf as children, so only the
	// core one needs precaching here.
	pResourceManifest->AddResource("particles/liroy_particles/explosion_freeze_core.vpcf");

	// Ethereal Rifle's traveling shot effect (EconomyShopPlugin's FireEtherealTracer/
	// EtherealTracerTick, via zm_spawn_particle every tick) - a small static green glow sprite,
	// authored fresh in this server's own frostg addon (content/csgo_addons/frostg/particles/
	// ethereal_orb.vpcf, compiled via resourcecompiler.exe) after reusing Spitter's acid particle
	// looked wrong here (that one has its own built-in scatter/decay behavior baked in, meant for
	// a splash effect, not a clean traveling dot).
	pResourceManifest->AddResource("particles/ethereal_orb.vpcf");

	// Spitter zombie class ability's acid spit effects (EconomyShopPlugin, via zm_spawn_particle) -
	// spitter_acid is the original hit effect, no longer used directly but left precached in case
	// it comes back; part10_acid2/part10_acid2_burst are the travel-trail + impact-burst pair
	// currently used.
	pResourceManifest->AddResource("particles/zmbio/spitter_acid.vpcf");
	pResourceManifest->AddResource("particles/kolka/part10_acid2.vpcf");
	pResourceManifest->AddResource("particles/kolka/part10_acid2_burst.vpcf");

	// IgnitePawn's burning particle (customio.cpp) - not precached anywhere already, extending it
	// to molotovs below (previously HE-grenade-only) means it's about to get used a lot more.
	pResourceManifest->AddResource(g_cvarBurnParticle.Get().String());
}

// Humans-only noblock (2026-11-19, user): mp_solid_teammates works for both teams at once, so instead every living human
// interacts as an extra layer (bit 53, unused: CS2's layers end at index 39) and excludes that same layer. Two humans
// exclude each other; a zombie never has the bit, so humans and zombies still collide, and zombies with each other.
// Same mechanism as upstream's setinteraction test command. Re-applied every 0.2 s because a spawn or team change
// rebuilds the pawn's collision attribute.
static constexpr uint64 ZM_HUMAN_NOBLOCK_LAYER = (uint64)1 << 53;

static void ZM_HumanNoblockTick()
{
	if (!GetGlobals())
		return;

	bool bEnabled = g_cvarZMEnable.Get() && g_cvarZMHumanNoblock.Get() && g_cvarZMHumanNoblockLayer.Get();
	for (int i = 0; i < GetGlobals()->maxClients; i++)
	{
		CCSPlayerController* pController = CCSPlayerController::FromSlot(i);
		if (!pController || !pController->IsConnected())
			continue;

		CCSPlayerPawn* pPawn = pController->GetPlayerPawn();
		if (!pPawn || !pPawn->m_pCollision())
			continue;

		bool bWant = bEnabled && pPawn->IsAlive() && pPawn->m_iTeamNum() == CS_TEAM_CT;
		uint64 as = pPawn->m_pCollision->m_collisionAttribute().m_nInteractsAs;
		uint64 exclude = pPawn->m_pCollision->m_collisionAttribute().m_nInteractsExclude;
		uint64 newAs = bWant ? (as | ZM_HUMAN_NOBLOCK_LAYER) : (as & ~ZM_HUMAN_NOBLOCK_LAYER);
		uint64 newExclude = bWant ? (exclude | ZM_HUMAN_NOBLOCK_LAYER) : (exclude & ~ZM_HUMAN_NOBLOCK_LAYER);
		if (newAs == as && newExclude == exclude)
			continue;

		pPawn->m_pCollision->m_collisionAttribute().m_nInteractsAs = newAs;
		pPawn->m_pCollision->m_collisionAttribute().m_nInteractsExclude = newExclude;
		pPawn->CollisionRulesChanged();
	}
}

// Second way (2026-11-20, user: the first two did nothing in game): a living human's pawn is put in collision group
// INTERACTIVE_DEBRIS, which "collides with everything except other interactive debris or debris" - so humans pass through
// humans and still collide with zombies (group PLAYER). Collision groups are what upstream's cs2f_noblock_enable (DEBRIS on
// every player) uses, so they do decide player-vs-player in CS2. The pawn's own group is put back when it stops being a
// living human. Re-applied every 0.2 s: a spawn resets the group.
static uint8 g_iHumanNoblockOldGroup[MAXPLAYERS] = {};
static bool g_bHumanNoblockGroupSet[MAXPLAYERS] = {};

static void ZM_SetPawnCollisionGroup(CCSPlayerPawn* pPawn, uint8 group)
{
	pPawn->m_pCollision->m_CollisionGroup = group;
	pPawn->m_pCollision->m_collisionAttribute().m_nCollisionGroup = group;
	pPawn->CollisionRulesChanged();
}

static void ZM_HumanNoblockGroupTick()
{
	if (!GetGlobals())
		return;

	bool bEnabled = g_cvarZMEnable.Get() && g_cvarZMHumanNoblock.Get() && (g_cvarZMHumanNoblockMode.Get() & 2);
	const uint8 groupNoblock = COLLISION_GROUP_INTERACTIVE_DEBRIS;
	for (int i = 0; i < GetGlobals()->maxClients && i < MAXPLAYERS; i++)
	{
		CCSPlayerController* pController = CCSPlayerController::FromSlot(i);
		CCSPlayerPawn* pPawn = pController && pController->IsConnected() ? pController->GetPlayerPawn() : nullptr;
		if (!pPawn || !pPawn->m_pCollision())
		{
			g_bHumanNoblockGroupSet[i] = false;
			continue;
		}

		bool bWant = bEnabled && pPawn->IsAlive() && pPawn->m_iTeamNum() == CS_TEAM_CT;
		uint8 group = pPawn->m_pCollision->m_CollisionGroup;
		if (bWant)
		{
			if (group == groupNoblock)
				continue;
			g_iHumanNoblockOldGroup[i] = group;
			g_bHumanNoblockGroupSet[i] = true;
			ZM_SetPawnCollisionGroup(pPawn, groupNoblock);
		}
		else if (g_bHumanNoblockGroupSet[i])
		{
			g_bHumanNoblockGroupSet[i] = false;
			if (group == groupNoblock)
				ZM_SetPawnCollisionGroup(pPawn, g_iHumanNoblockOldGroup[i] ? g_iHumanNoblockOldGroup[i] : (uint8)COLLISION_GROUP_PLAYER);
		}
	}
}

// Diagnostics for the noblock (2026-11-20): every pawn's team, collision group and interaction layers, so a server console
// dump with mp_solid_teammates 0 / 1 shows what CS2 changes for teammates
CON_COMMAND_F(zm_collision_dump, "Print every player pawn's collision group and interaction layers", FCVAR_SPONLY | FCVAR_LINKED_CONCOMMAND)
{
	if (!GetGlobals())
		return;
	static ConVarRefAbstract mp_solid_teammates("mp_solid_teammates");
	ConMsg("zm_collision_dump: mp_solid_teammates %d, zm_human_noblock %d, mode %d\n", mp_solid_teammates.GetInt(), g_cvarZMHumanNoblock.Get() ? 1 : 0, g_cvarZMHumanNoblockMode.Get());
	for (int i = 0; i < GetGlobals()->maxClients; i++)
	{
		CCSPlayerController* pController = CCSPlayerController::FromSlot(i);
		if (!pController || !pController->IsConnected())
			continue;
		CCSPlayerPawn* pPawn = pController->GetPlayerPawn();
		if (!pPawn || !pPawn->m_pCollision())
			continue;
		auto& attr = pPawn->m_pCollision->m_collisionAttribute();
		ConMsg("  slot %d team %d alive %d group %d attrgroup %d solid %d as %llx with %llx exclude %llx  %s\n", i, (int)pPawn->m_iTeamNum(),
			   pPawn->IsAlive() ? 1 : 0, (int)pPawn->m_pCollision->m_CollisionGroup(), (int)attr.m_nCollisionGroup(), (int)pPawn->m_pCollision->m_nSolidType(),
			   (unsigned long long)attr.m_nInteractsAs(), (unsigned long long)attr.m_nInteractsWith(), (unsigned long long)attr.m_nInteractsExclude(),
			   pController->GetPlayerName().c_str());
	}
}

void ZM_OnLevelInit()
{
	CTimer::Create(0.2f, TIMERFLAG_MAP, []() {
		ZM_HumanNoblockGroupTick();
		return 0.2f;
	});

	CTimer::Create(0.2f, TIMERFLAG_MAP, []() {
		ZM_HumanNoblockTick();
		return 0.2f;
	});

	g_ZMRoundState = EZMRoundState::ROUND_START;

	// Delay one tick to override any .cfg's
	CTimer::Create(0.02f, TIMERFLAG_MAP, []() {
		// Here we force some cvars that are necessary for the gamemode
		g_pEngineServer2->ServerCommand("mp_give_player_c4 0");
		g_pEngineServer2->ServerCommand("mp_friendlyfire 0");
		g_pEngineServer2->ServerCommand("mp_ignore_round_win_conditions 1");
		// Necessary to fix bots kicked/joining infinitely when forced to CT https://github.com/Source2ZE/ZombieReborn/issues/64
		g_pEngineServer2->ServerCommand("bot_quota_mode fill");
		g_pEngineServer2->ServerCommand("mp_autoteambalance 0");

		return -1.0f;
	});

	g_pZRWeaponConfig->LoadWeaponConfig(EZRGameMode::GAMEMODE_ZM);
	g_pZRHitgroupConfig->LoadHitgroupConfig(EZRGameMode::GAMEMODE_ZM);
	ZM_SetupCTeams();
}

void ZM_RespawnAll()
{
	if (!GetGlobals())
		return;

	for (int i = 0; i < GetGlobals()->maxClients; i++)
	{
		CCSPlayerController* pController = CCSPlayerController::FromSlot(i);

		if (!pController || pController->m_bIsHLTV || (pController->m_iTeamNum() != CS_TEAM_CT && pController->m_iTeamNum() != CS_TEAM_T))
			continue;

		ZEPlayer* pPlayer = pController->GetZEPlayer();
		if (pPlayer)
		{
			pPlayer->SetHumanTeleUsages(0);
			pPlayer->SetZombieTeleUsages(0);
			pPlayer->SetHitsFromZombies(0);
			pPlayer->SetFrozen(false);
		}

		pController->Respawn();

	}
}

// EconomyShopPlugin's Nemesis mode (2026-11-27): the Nemesis' knife kills instead of infecting (armor doesn't help), and
// nobody respawns for the rest of that round - killed humans watch until it ends, a dead Nemesis stays dead (zombies
// respawn only while g_bRespawnEnabled). Set with zm_set_nemesis <slot> once the Nemesis is picked; reset every round.
static int g_iZMNemesisSlot = -1;

CON_COMMAND_F(zm_set_nemesis, "<player_slot|-1> - The Nemesis of this round (its knife kills, no respawns), -1 = none", FCVAR_SPONLY | FCVAR_LINKED_CONCOMMAND)
{
	if (args.ArgC() < 2)
	{
		ConMsg("zm_set_nemesis: usage: zm_set_nemesis <player_slot|-1>\n");
		return;
	}
	g_iZMNemesisSlot = V_StringToInt32(args[1], -1);
	if (g_iZMNemesisSlot >= 0)
		g_bRespawnEnabled = false;
}

void ZM_ToggleRespawn(bool force = false, bool value = false)
{
	if ((!force && !g_bRespawnEnabled) || (force && value))
	{
		g_bRespawnEnabled = true;
		ZM_RespawnAll();
	}
	else
	{
		g_bRespawnEnabled = false;
		ZM_CheckTeamWinConditions(CS_TEAM_CT);
	}
}

void ZM_OnRoundPrestart(IGameEvent* pEvent)
{
	g_iZMNemesisSlot = -1;
	// Gamerules may not be available earlier, so easiest to just enforce this here
	if (g_pGameRules)
	{
		g_pGameRules->m_iMaxNumCTs = 64;
		g_pGameRules->m_iMaxNumTerrorists = 64;
	}

	g_ZMRoundState = EZMRoundState::ROUND_START;
	ZM_ToggleRespawn(true, true);

	if (!GetGlobals())
		return;

	for (int i = 0; i < GetGlobals()->maxClients; i++)
	{
		CCSPlayerController* pController = CCSPlayerController::FromSlot(i);

		if (!pController || pController->m_bIsHLTV)
			continue;

		// Only do this for Ts, ignore CTs and specs
		if (pController->m_iTeamNum() == CS_TEAM_T)
			pController->SwitchTeam(CS_TEAM_CT);

		CCSPlayerPawn* pPawn = pController->GetPlayerPawn();

		// Prevent damage that occurs between now and when the round restart is finished
		// Somehow CT filtered nukes can apply damage during the round restart (all within CCSGameRules::RestartRound)
		// And if everyone was a zombie at this moment, they will all die and trigger ANOTHER round restart which breaks everything
		if (pPawn)
			pPawn->m_bTakesDamage = false;
	}

	g_MotherZombies.clear();
}

void ZM_SetupRespawnToggler()
{
	CBaseEntity* relay = CreateEntityByName("logic_relay");
	CEntityKeyValues* pKeyValues = new CEntityKeyValues();

	pKeyValues->SetString("targetname", "zr_toggle_respawn");
	relay->DispatchSpawn(pKeyValues);
	g_hRespawnToggler = relay->GetHandle();
}

void ZM_SetupCTeams()
{
	CTeam* pTeam = nullptr;
	while (nullptr != (pTeam = (CTeam*)UTIL_FindEntityByClassname(pTeam, "cs_team_manager")))
		if (pTeam->m_iTeamNum() == CS_TEAM_CT)
			g_hTeamCT = pTeam->GetHandle();
		else if (pTeam->m_iTeamNum() == CS_TEAM_T)
			g_hTeamT = pTeam->GetHandle();
}

void ZM_OnRoundStart(IGameEvent* pEvent)
{
	// Reset here (not just letting it sit at whatever it was left at) so a stale value from a
	// prior round/plugin reload can't be misread as an already-in-progress countdown by anything
	// polling this cvar (e.g. EconomyShopPlugin's countdown sounds) during the freeze time window,
	// before ZM_StartInitialCountdown (called from ZM_OnRoundFreezeEnd) starts writing real values.
	g_cvarZMInfectCountdownSeconds.Set(-1);

	ZM_SetupRespawnToggler();
	ClientPrintAll(HUD_PRINTTALK, ZM_PREFIX "The game is \x05Humans vs. Zombies\x01, the goal for zombies is to infect all humans by knifing them.");

	if (g_cvarZMInfectSpawnWarning.Get() && g_cvarZMInfectSpawnType.Get() == (int)EZMSpawnType::ZM_IN_PLACE)
		ClientPrintAll(HUD_PRINTTALK, ZM_PREFIX "Classic spawn is enabled! Zombies will be \x07spawning between humans\x01!");

	if (!GetGlobals())
		return;

	for (int i = 0; i < GetGlobals()->maxClients; i++)
	{
		CCSPlayerController* pController = CCSPlayerController::FromSlot(i);

		// IsConnected() guards against a slot that's mid-disconnect/reconnect (e.g. a mass
		// bot kick+rejoin during a match restart) still holding a stale/reused controller
		// pointer here - a plain null check alone doesn't catch that, same pattern already
		// used elsewhere in this file (e.g. ZM_OnPlayerHurt, ZM_ClientCommand_JoinTeam).
		if (!pController || !pController->IsConnected())
			continue;

		ZEPlayer* pPlayer = pController->GetZEPlayer();
		if (pPlayer)
		{
			pPlayer->SetHumanTeleUsages(0);
			pPlayer->SetZombieTeleUsages(0);
			pPlayer->SetHitsFromZombies(0);
			pPlayer->SetFrozen(false);
		}

		CCSPlayerPawn* pPawn = pController->GetPlayerPawn();

		// Now we can enable damage back
		if (pPawn)
			pPawn->m_bTakesDamage = true;
	}
}

void ZM_OnPlayerSpawn(CCSPlayerController* pController)
{
	// delay infection a bit
	bool bInfect = g_ZMRoundState == EZMRoundState::POST_INFECTION;

	// We're infecting this guy with a delay, disable all damage as they have 100 hp until then
	// also set team immediately in case the spawn teleport is team filtered
	if (bInfect)
	{
		if (pController->GetPawn())
			pController->GetPawn()->m_bTakesDamage(false);

		pController->SwitchTeam(CS_TEAM_T);
	}
	else
	{
		pController->SwitchTeam(CS_TEAM_CT);
	}

	CHandle<CCSPlayerController> handle = pController->GetHandle();
	CTimer::Create(0.05f, TIMERFLAG_MAP | TIMERFLAG_ROUND, [handle, bInfect]() {
		CCSPlayerController* pController = (CCSPlayerController*)handle.Get();
		if (!pController)
			return -1.0f;
		if (bInfect)
			ZM_Infect(pController, pController, true);
		else
			ZM_Cure(pController);
		return -1.0f;
	});
}

void ZM_ApplyKnockback(CCSPlayerPawn* pHuman, CCSPlayerPawn* pVictim, float flDamage, const char* szWeapon, int hitgroup, float classknockback)
{
	std::shared_ptr<ZRWeapon> pWeapon = g_pZRWeaponConfig->FindWeapon(szWeapon);
	std::shared_ptr<ZRHitgroup> pHitgroup = g_pZRHitgroupConfig->FindHitgroupIndex(hitgroup);
	// player shouldn't be able to pick up that weapon in the first place, but just in case
	if (!pWeapon)
		return;
	float flWeaponKnockbackScale = pWeapon->flKnockback;
	float flHitgroupKnockbackScale = 1.0f;

	if (pHitgroup)
		flHitgroupKnockbackScale = pHitgroup->flKnockback;

	Vector vecKnockback;
	AngleVectors(pHuman->m_angEyeAngles(), &vecKnockback);
	vecKnockback *= (flDamage * g_cvarZMKnockbackScale.Get() * flWeaponKnockbackScale * flHitgroupKnockbackScale * classknockback);
	pVictim->m_vecAbsVelocity = pVictim->m_vecAbsVelocity() + vecKnockback;
}

void ZM_ApplyKnockbackExplosion(CBaseEntity* pProjectile, CCSPlayerPawn* pVictim, int iDamage, bool bMolotov)
{
	std::shared_ptr<ZRWeapon> pWeapon = g_pZRWeaponConfig->FindWeapon(pProjectile->GetClassname());
	if (!pWeapon)
		return;
	float flWeaponKnockbackScale = pWeapon->flKnockback;

	Vector vecDisplacement = pVictim->GetAbsOrigin() - pProjectile->GetAbsOrigin();
	vecDisplacement.z += 36;
	VectorNormalize(vecDisplacement);
	Vector vecKnockback = vecDisplacement;

	if (bMolotov)
		vecKnockback.z = 0;

	vecKnockback *= (iDamage * g_cvarZMKnockbackScale.Get() * flWeaponKnockbackScale);
	pVictim->m_vecAbsVelocity = pVictim->m_vecAbsVelocity() + vecKnockback;
}

void ZM_FakePlayerDeath(CCSPlayerController* pAttackerController, CCSPlayerController* pVictimController, const char* szWeapon, bool bDontBroadcast)
{
	if (!pVictimController->m_bPawnIsAlive())
		return;

	IGameEvent* pEvent = g_gameEventManager->CreateEvent("player_death");

	if (!pEvent)
		return;

	pEvent->SetPlayer("userid", pVictimController->GetPlayerSlot());
	pEvent->SetPlayer("attacker", pAttackerController->GetPlayerSlot());
	pEvent->SetInt("assister", 65535);
	pEvent->SetInt("assister_pawn", -1);
	pEvent->SetString("weapon", szWeapon);
	pEvent->SetBool("infected", true);

	g_gameEventManager->FireEvent(pEvent, bDontBroadcast);
}

// Zombies fight with bare hands (2026-12-31, user): they still carry a knife, but an invisible one, so only the player model's
// first-person arms and their swing are left. The invisible model's skeleton (zm_bare_hands_open_right) picks our own first-person
// graph in frostg: the karambit's claw-like swings with the right fingers open like the left ones. The first version (karambit type
// with an empty model) showed a fist around a knife that wasn't there.
// Zombie Killers keep a real knife - EconomyShopPlugin tells who picked one with zm_zombie_knife, before the infection or
// respawn that puts the pick into effect. Mother zombies always have bare hands (they keep their own model over a killer's).
CConVar<bool> g_cvarZMZombieHands("zm_zombie_hands", FCVAR_NONE, "Whether zombies have bare hands instead of a visible knife", true);
static constexpr int KNIFE_DEF_INDEX = 42; // weapon_knife, what the shop's Katana (the same kind of model) runs on
static bool g_bZMKeepsKnife[MAXPLAYERS] = {};

CON_COMMAND_F(zm_zombie_knife, "<player_slot> <0|1> - 1 = this player's zombie holds a visible knife (Zombie Killers), 0 = bare hands", FCVAR_SPONLY | FCVAR_LINKED_CONCOMMAND)
{
	if (args.ArgC() < 3)
	{
		ConMsg("zm_zombie_knife: usage: zm_zombie_knife <player_slot> <0|1>\n");
		return;
	}
	int iSlot = V_StringToInt32(args[1], -1);
	if (iSlot >= 0 && iSlot < MAXPLAYERS)
		g_bZMKeepsKnife[iSlot] = V_StringToInt32(args[2], 0) != 0;
}

// Must run in the same call that gives the knife: a client builds the first-person model when the weapon is first drawn
static void ZM_MakeBareHands(CBasePlayerWeapon* pKnife)
{
	char szDefIndex[8];
	V_snprintf(szDefIndex, sizeof(szDefIndex), "%d", KNIFE_DEF_INDEX);
	pKnife->AcceptInput("ChangeSubclass", szDefIndex);

	// A player's own inventory knife (and its skin) must not come through either
	CEconItemView& item = pKnife->m_AttributeManager().m_Item();
	item.m_bInitialized = true;
	item.m_iItemDefinitionIndex = KNIFE_DEF_INDEX;
	item.m_iItemID = 0;
	item.m_iItemIDLow = 0;
	item.m_iItemIDHigh = 0;
	item.m_AttributeList().m_Attributes()->RemoveAll();
	item.m_NetworkedDynamicAttributes().m_Attributes()->RemoveAll();
	pKnife->SetModel(ZM_BARE_HANDS_MODEL);
}

void ZM_StripAndGiveKnife(CCSPlayerPawn* pPawn, bool bMotherZombie = false)
{
	CCSPlayer_ItemServices* pItemServices = pPawn->m_pItemServices();
	CCSPlayer_WeaponServices* pWeaponServices = pPawn->m_pWeaponServices();

	// it can sometimes be null when player joined on the very first round?
	if (!pItemServices || !pWeaponServices)
		return;

	pPawn->DropMapWeapons();
	pItemServices->StripPlayerWeapons(true);

	if (pPawn->m_iTeamNum == CS_TEAM_T)
	{
		CBasePlayerWeapon* pKnife = pItemServices->GiveNamedItem("weapon_knife_t");
		CCSPlayerController* pController = pPawn->GetOriginalController();
		int iSlot = pController ? pController->GetPlayerSlot() : -1;
		bool bKeepsKnife = !bMotherZombie && iSlot >= 0 && iSlot < MAXPLAYERS && g_bZMKeepsKnife[iSlot];

		if (pKnife && g_cvarZMZombieHands.Get() && !bKeepsKnife)
			ZM_MakeBareHands(pKnife);
	}
	else if (pPawn->m_iTeamNum == CS_TEAM_CT)
	{
		pItemServices->GiveNamedItem("weapon_knife");

		ConVarRefAbstract mp_free_armor("mp_free_armor");

		if (mp_free_armor.GetInt() == 1 || g_cvarFreeArmor.GetInt() == 1)
			pItemServices->GiveNamedItem("item_kevlar");
		else if (mp_free_armor.GetInt() == 2 || g_cvarFreeArmor.GetInt() == 2)
			pItemServices->GiveNamedItem("item_assaultsuit");
	}

	CUtlVector<CHandle<CBasePlayerWeapon>>* weapons = pWeaponServices->m_hMyWeapons();

	FOR_EACH_VEC(*weapons, i)
	{
		CBasePlayerWeapon* pWeapon = (*weapons)[i].Get();

		if (pWeapon && pWeapon->GetWeaponVData()->m_GearSlot() == GEAR_SLOT_KNIFE)
		{
			// Normally this isn't necessary, but there's a small window if infected right after throwing a grenade where this is needed
			pWeaponServices->SelectItem(pWeapon);
			break;
		}
	}
}

void ZM_Cure(CCSPlayerController* pTargetController)
{
	if (pTargetController->m_iTeamNum() == CS_TEAM_T)
		pTargetController->SwitchTeam(CS_TEAM_CT);

	ZEPlayer* pZEPlayer = pTargetController->GetZEPlayer();

	if (pZEPlayer)
		pZEPlayer->SetInfectState(false);

	CCSPlayerPawn* pTargetPawn = (CCSPlayerPawn*)pTargetController->GetPawn();
	if (!pTargetPawn)
		return;

	g_pZRPlayerClassManager->ApplyPreferredOrDefaultHumanClass(pTargetPawn);
}

float ZM_MoanTimer(ZEPlayerHandle hPlayer)
{
	if (!hPlayer.IsValid())
		return -1.f;

	if (!hPlayer.Get()->IsInfected())
		return -1.f;

	CCSPlayerPawn* pPawn = CCSPlayerController::FromSlot(hPlayer.GetPlayerSlot())->GetPlayerPawn();

	if (!pPawn || pPawn->m_iTeamNum == CS_TEAM_CT)
		return -1.f;

	// This guy is dead but still infected, and corpses are quiet
	if (!pPawn->IsAlive())
		return g_cvarZMMoanInterval.Get();

	pPawn->EmitSound("zr.amb.zombie_voice_idle");

	return g_cvarZMMoanInterval.Get();
}

void ZM_InfectShake(CCSPlayerController* pController)
{
	if (!pController || !pController->IsConnected() || pController->IsBot() || !g_cvarZMInfectShake.Get())
		return;

	INetworkMessageInternal* pNetMsg = g_pNetworkMessages->FindNetworkMessagePartial("Shake");

	auto data = pNetMsg->AllocateMessage()->ToPB<CUserMessageShake>();

	data->set_duration(g_cvarZMInfectShakeDuration.Get());
	data->set_frequency(g_cvarZMInfectShakeFrequency.Get());
	data->set_amplitude(g_cvarZMInfectShakeAmplitude.Get());
	data->set_command(0);

	CSingleRecipientFilter filter(pController->GetPlayerSlot());
	g_gameEventSystem->PostEventAbstract(-1, false, &filter, pNetMsg, data, 0);

	delete data;
}

std::vector<SpawnPoint*> ZM_GetSpawns()
{
	std::vector<SpawnPoint*> spawns;

	if (!g_pGameRules)
		return spawns;

	auto ctSpawns = g_pGameRules->m_CTSpawnPoints();
	auto tSpawns = g_pGameRules->m_TerroristSpawnPoints();

	FOR_EACH_VEC(*ctSpawns, i)
	{
		SpawnPoint* pSpawn = (*ctSpawns)[i].Get();

		if (pSpawn)
			spawns.push_back(pSpawn);
	}

	FOR_EACH_VEC(*tSpawns, i)
	{
		SpawnPoint* pSpawn = (*tSpawns)[i].Get();

		if (pSpawn)
			spawns.push_back(pSpawn);
	}

	if (!spawns.size())
		Panic("There are no spawns!\n");

	return spawns;
}

void ZM_Infect(CCSPlayerController* pAttackerController, CCSPlayerController* pVictimController, bool bDontBroadcast)
{
	// This can be null if the victim disconnected right before getting hit AND someone joined in their place immediately, thus replacing the controller
	if (!pVictimController)
		return;

	if (pVictimController->m_iTeamNum() == CS_TEAM_CT)
		pVictimController->SwitchTeam(CS_TEAM_T);

	ZM_CheckTeamWinConditions(CS_TEAM_T);

	ZM_FakePlayerDeath(pAttackerController, pVictimController, "knife", bDontBroadcast); // or any other killicon

	CCSPlayerPawn* pVictimPawn = (CCSPlayerPawn*)pVictimController->GetPawn();
	if (!pVictimPawn)
		return;

	ZEPlayer* pAttacker = pAttackerController->GetZEPlayer();
	if (pAttacker)
	{
		int health = 0;
		std::shared_ptr<ZRClass> activeClass = pAttacker->GetActiveZRClass();
		if (activeClass && activeClass->iTeam == CS_TEAM_T)
			health = static_pointer_cast<ZRZombieClass>(activeClass)->iHealthOnZombification;

		if (health > 0)
		{
			CCSPlayerPawn* pAttackerPawn = (CCSPlayerPawn*)pAttackerController->GetPawn();
			if (!pAttackerPawn)
				return;

			if (pAttackerPawn->m_iHealth() < pAttackerPawn->m_iMaxHealth())
			{
				int iHealth = pAttackerPawn->m_iHealth() + health;
				pAttackerPawn->m_iHealth = pAttackerPawn->m_iMaxHealth() < iHealth ? pAttackerPawn->m_iMaxHealth() : iHealth;
			}
		}
	}

	// We disabled damage due to the delayed infection, restore
	pVictimPawn->m_bTakesDamage(true);

	pVictimPawn->EmitSound("zr.amb.scream");

	ZM_StripAndGiveKnife(pVictimPawn);

	g_pZRPlayerClassManager->ApplyPreferredOrDefaultZombieClass(pVictimPawn);

	ZM_InfectShake(pVictimController);

	ZEPlayer* pZEPlayer = pVictimController->GetZEPlayer();

	if (pZEPlayer && !pZEPlayer->IsInfected())
	{
		pZEPlayer->SetInfectState(true);

		ZEPlayerHandle hPlayer = pZEPlayer->GetHandle();
		CTimer::Create(rand() % (int)g_cvarZMMoanInterval.Get(), TIMERFLAG_MAP | TIMERFLAG_ROUND, [hPlayer]() { return ZM_MoanTimer(hPlayer); });
	}
}

void ZM_InfectMotherZombie(CCSPlayerController* pVictimController, std::vector<SpawnPoint*> spawns)
{
	CCSPlayerPawn* pVictimPawn = (CCSPlayerPawn*)pVictimController->GetPawn();
	if (!pVictimPawn)
		return;

	pVictimController->SwitchTeam(CS_TEAM_T);

	ZM_FakePlayerDeath(pVictimController, pVictimController, "knife", true); // not sent to clients

	ZM_StripAndGiveKnife(pVictimPawn, true);

	// pick random spawn point
	if (g_cvarZMInfectSpawnType.Get() == (int)EZMSpawnType::ZM_RESPAWN)
	{
		int randomindex = rand() % spawns.size();
		Vector origin = spawns[randomindex]->GetAbsOrigin();
		QAngle rotation = spawns[randomindex]->GetAbsRotation();

		pVictimPawn->Teleport(&origin, &rotation, &vec3_origin);
	}

	pVictimPawn->EmitSound("zr.amb.scream");

	std::shared_ptr<ZRZombieClass> pClass = g_pZRPlayerClassManager->GetZombieClass("MotherZombie");
	if (pClass)
		g_pZRPlayerClassManager->ApplyZombieClass(pClass, pVictimPawn);
	else
		g_pZRPlayerClassManager->ApplyPreferredOrDefaultZombieClass(pVictimPawn);

	ZM_InfectShake(pVictimController);

	ZEPlayer* pZEPlayer = pVictimController->GetZEPlayer();

	pZEPlayer->SetInfectState(true);

	ZEPlayerHandle hPlayer = pZEPlayer->GetHandle();
	CTimer::Create(rand() % (int)g_cvarZMMoanInterval.Get(), TIMERFLAG_MAP | TIMERFLAG_ROUND, [hPlayer]() { return ZM_MoanTimer(hPlayer); });

	g_MotherZombies.push_back(hPlayer);
}

// make players who've been picked as MZ recently less likely to be picked again
// store a variable in ZEPlayer, which gets initialized with value 100 if they are picked to be a mother zombie
// the value represents a % chance of the player being skipped next time they are picked to be a mother zombie
// If the player is skipped, next random player is picked to be mother zombie (and same skip chance logic applies to him)
// the variable gets decreased by 20 every round
void ZM_InitialInfection()
{
	if (!GetGlobals())
		return;

	// mz infection candidates
	std::vector<CCSPlayerController*> vecCandidateControllers;
	for (int i = 0; i < GetGlobals()->maxClients; i++)
	{
		CCSPlayerController* pController = CCSPlayerController::FromSlot(i);
		if (!pController || !pController->IsConnected() || pController->m_iTeamNum() != CS_TEAM_CT)
			continue;

		CCSPlayerPawn* pPawn = (CCSPlayerPawn*)pController->GetPawn();
		if (!pPawn || !pPawn->IsAlive())
			continue;

		vecCandidateControllers.push_back(pController);
	}

	// the num of mz to infect
	int iMZToInfect = vecCandidateControllers.size() / g_cvarZMInfectSpawnMZRatio.Get();
	iMZToInfect = g_cvarZMInfectSpawnMinCount.Get() > iMZToInfect ? g_cvarZMInfectSpawnMinCount.Get() : iMZToInfect;
	bool vecIsMZ[MAXPLAYERS] = {false};

	if (vecCandidateControllers.size() < g_cvarZMInfectSpawnMinCountReq.Get())
		iMZToInfect = 0;

	// get spawn points
	std::vector<SpawnPoint*> spawns = ZM_GetSpawns();
	if (g_cvarZMInfectSpawnType.Get() == (int)EZRSpawnType::RESPAWN && !spawns.size())
	{
		ClientPrintAll(HUD_PRINTTALK, ZM_PREFIX "There are no spawns!");
		return;
	}

	// infect
	int iFailSafeCounter = 0;
	while (iMZToInfect > 0)
	{
		// If we somehow don't have enough mother zombies after going through the players 5 times,
		if (iFailSafeCounter >= 5)
		{
			for (int i = 0; i < vecCandidateControllers.size(); i++)
			{
				// at 5, reset everyone's immunity but mother zombies from this and last round
				// at 6, reset everyone's immunity but mother zombies from this round
				ZEPlayer* pPlayer = vecCandidateControllers[i]->GetZEPlayer();
				if (pPlayer->GetImmunity() < 100 || (iFailSafeCounter >= 6 && !vecIsMZ[i]))
					pPlayer->SetImmunity(0);
			}
		}

		// a list of player who survived the previous mz roll of this round
		std::vector<CCSPlayerController*> vecSurvivorControllers;
		for (CCSPlayerController* pController : vecCandidateControllers)
		{
			// don't even bother with picked mz or player with 100 immunity
			ZEPlayer* pPlayer = pController->GetZEPlayer();
			if (pPlayer && pPlayer->GetImmunity() < 100)
				vecSurvivorControllers.push_back(pController);
		}

		// no enough human even after triggering fail safe
		if (iFailSafeCounter >= 6 && vecSurvivorControllers.size() == 0)
			break;

		while (vecSurvivorControllers.size() > 0 && iMZToInfect > 0)
		{
			int randomindex = rand() % vecSurvivorControllers.size();

			CCSPlayerController* pController = (CCSPlayerController*)vecSurvivorControllers[randomindex];
			CCSPlayerPawn* pPawn = (CCSPlayerPawn*)pController->GetPawn();
			ZEPlayer* pPlayer = vecSurvivorControllers[randomindex]->GetZEPlayer();
			// roll for immunity
			if (rand() % 100 < pPlayer->GetImmunity())
			{
				vecSurvivorControllers.erase(vecSurvivorControllers.begin() + randomindex);
				continue;
			}

			ZM_InfectMotherZombie(pController, spawns);
			pPlayer->SetImmunity(100);
			vecIsMZ[pPlayer->GetPlayerSlot().Get()] = true;

			iMZToInfect--;
		}
		iFailSafeCounter++;
	}

	// reduce everyone's immunity except mz
	for (int i = 0; i < GetGlobals()->maxClients; i++)
	{
		ZEPlayer* pPlayer = g_playerManager->GetPlayer(i);
		if (!pPlayer || vecIsMZ[i])
			continue;

		pPlayer->SetImmunity(pPlayer->GetImmunity() - g_cvarZMMZImmunityReduction.Get());
	}

	if (g_cvarZMRespawnDelay.Get() < 0.0f)
		g_bRespawnEnabled = false;

	if (g_cvarZMInfectHudText.Get())
		SendHudMessageAll(4, EHudPriority::InfectionCountdown, "First infection has started!");
	ClientPrintAll(HUD_PRINTTALK, ZM_PREFIX "First infection has started! Good luck, survivors!");
	g_ZMRoundState = EZMRoundState::POST_INFECTION;
}

void ZM_StartInitialCountdown()
{
	if (g_cvarZMInfectSpawnTimeMin.Get() > g_cvarZMInfectSpawnTimeMax.Get())
		g_cvarZMInfectSpawnTimeMin.Set(g_cvarZMInfectSpawnTimeMax.Get());

	// Only the newest countdown may run: a second one started in the same round (another
	// round_freeze_end) made zm_infect_countdown_seconds jump between two values, and
	// EconomyShopPlugin announced numbers twice over each other.
	static int s_iCountdownGeneration = 0;
	const int iGeneration = ++s_iCountdownGeneration;

	int iRand = rand();
	auto iSecondsElapsed = std::make_shared<int>(0);
	CTimer::Create(0.0f, TIMERFLAG_MAP | TIMERFLAG_ROUND, [iRand, iSecondsElapsed, iGeneration]() {
		if (g_ZMRoundState != EZMRoundState::ROUND_START || iGeneration != s_iCountdownGeneration)
			return -1.0f;

		int g_iInfectionCountDown = g_cvarZMInfectSpawnTimeMin.Get() + (iRand % (g_cvarZMInfectSpawnTimeMax.Get() - g_cvarZMInfectSpawnTimeMin.Get() + 1));
		g_iInfectionCountDown -= *iSecondsElapsed;

		g_cvarZMInfectCountdownSeconds.Set(g_iInfectionCountDown);

		if (g_iInfectionCountDown <= 0)
		{
			g_cvarZMInfectCountdownSeconds.Set(-1);
			ZM_InitialInfection();
			return -1.0f;
		}

		if (g_cvarZMInfectCountdown.Get() && g_iInfectionCountDown <= 60)
		{
			char classicSpawnMsg[256];

			if (g_cvarZMInfectSpawnWarning.Get() && g_cvarZMInfectSpawnType.Get() == (int)EZMSpawnType::ZM_IN_PLACE)
				V_snprintf(classicSpawnMsg, sizeof(classicSpawnMsg), "<span color='#940000'>WARNING: </span><span color='#FF3333'>Zombies will spawn between humans!</span><br>\u00A0<br>");
			else
				V_snprintf(classicSpawnMsg, sizeof(classicSpawnMsg), "");

			if (g_cvarZMInfectHudText.Get())
				SendHudMessageAll(2, EHudPriority::InfectionCountdown, "%sFirst infection in <span color='#00FF00'>%i %s</span>!", classicSpawnMsg, g_iInfectionCountDown, g_iInfectionCountDown == 1 ? "second" : "seconds");

			if (g_iInfectionCountDown % 5 == 0)
				ClientPrintAll(HUD_PRINTTALK, "%sFirst infection in \7%i %s\1!", ZM_PREFIX, g_iInfectionCountDown, g_iInfectionCountDown == 1 ? "second" : "seconds");
		}
		(*iSecondsElapsed)++;

		return 1.0f;
	});
}

bool ZM_Hook_OnTakeDamage_Alive(CTakeDamageInfo* pInfo, CCSPlayerPawn* pVictimPawn, bool bNotAlive)
{
	CCSPlayerPawn* pAttackerPawn = (CCSPlayerPawn*)pInfo->m_hAttacker.Get();

	if (!(pAttackerPawn && pVictimPawn && pAttackerPawn->IsPawn() && pVictimPawn->IsPawn()))
		return false;
	
	CCSPlayerController* pAttackerController = CCSPlayerController::FromPawn(pAttackerPawn);
	CCSPlayerController* pVictimController = CCSPlayerController::FromPawn(pVictimPawn);

	if (bNotAlive)
	{
		const char* pszAbilityClass = pInfo->m_hAbility.Get() ? pInfo->m_hAbility.Get()->GetClassname() : "";
		if (pAttackerPawn->m_iTeamNum() == CS_TEAM_T && pVictimPawn->m_iTeamNum() == CS_TEAM_CT && !V_strncmp(pszAbilityClass, "weapon_knife", 12))
		{
			// The Nemesis kills outright (zm_set_nemesis): the hit goes through as lethal damage instead of an infection
			// The Nemesis never infects (user, 2026-11-28): each hit takes exactly zm_armor_per_hit (50) of the armor while there is
			// any, otherwise 50 HP - a 100 HP human dies on the second hit. The knife's own damage varies (slash / stab / backstab),
			// so the hit is nullified and a separate 50 HP hit goes in right after, the zm_deal_damage way (no ability, so it doesn't
			// come back here as a knife hit).
			if (g_iZMNemesisSlot >= 0 && pAttackerController && pAttackerController->GetPlayerSlot() == g_iZMNemesisSlot)
			{
				int iPerHit = g_cvarZMArmorPerHit.Get() > 0 ? g_cvarZMArmorPerHit.Get() : 50;
				int iArmorLeft = pVictimPawn->m_ArmorValue();
				if (iArmorLeft > 0)
				{
					pVictimPawn->m_ArmorValue = iArmorLeft > iPerHit ? iArmorLeft - iPerHit : 0;
					if (g_cvarZMArmorHitSound.Get().Length() > 0)
						pVictimPawn->EmitSound(g_cvarZMArmorHitSound.Get().String());
					return true;
				}
				CHandle<CCSPlayerPawn> hVictim = pVictimPawn->GetHandle();
				CHandle<CCSPlayerPawn> hAttacker = pAttackerPawn->GetHandle();
				float flDamage = (float)iPerHit;
				CTimer::Create(0.0f, TIMERFLAG_MAP | TIMERFLAG_ROUND, [hVictim, hAttacker, flDamage]() {
					CCSPlayerPawn* pVictim = hVictim.Get();
					CCSPlayerPawn* pAttacker = hAttacker.Get();
					if (!pVictim || !pVictim->IsAlive() || !pAttacker)
						return -1.0f;
					CTakeDamageInfo info(pAttacker, pAttacker, nullptr, flDamage, DMG_SLASH);
					pVictim->TakeDamage(info);
					return -1.0f;
				});
				return true; // nullify the knife's own damage; the 50 HP hit follows
			}

			// Kevlar bought in EconomyShopPlugin's shop (2026-11-17): a zombie's knife hit takes zm_armor_per_hit of the
			// human's armor instead of infecting them, and they cry out; once the armor is gone the next hit infects
			int iArmor = pVictimPawn->m_ArmorValue();
			if (iArmor > 0 && g_cvarZMArmorPerHit.Get() > 0)
			{
				int iLeft = iArmor - g_cvarZMArmorPerHit.Get();
				pVictimPawn->m_ArmorValue = iLeft > 0 ? iLeft : 0;
				if (g_cvarZMArmorHitSound.Get().Length() > 0)
					pVictimPawn->EmitSound(g_cvarZMArmorHitSound.Get().String());
				return true; // nullify the damage
			}

			char msg[256];

			int times = 1;
			ZEPlayer* pPlayer = pVictimController->GetZEPlayer();
			if (pPlayer)
			{
				std::shared_ptr<ZRClass> activeClass = pPlayer->GetActiveZRClass();

				if (activeClass && activeClass->iTeam == CS_TEAM_CT)
					times = static_pointer_cast<ZRHumanClass>(activeClass)->iArmor;

				if (times > 1) // If armor is set.
				{
					int hits = pPlayer->GetHitsFromZombies();
					hits++;
					pPlayer->SetHitsFromZombies(hits);
					if (hits >= times)
					{
						// If hit more times than the armour then zombify
						ZM_Infect(pAttackerController, pVictimController, false);
					}
					return true; // nullify the damage
				}
			}

			ZM_Infect(pAttackerController, pVictimController, false);
			return true; // nullify the damage
		}
		return false;
	}
	else
	{
		if (g_cvarZMGroanChance.Get() && pVictimPawn->m_iTeamNum() == CS_TEAM_T && (rand() % g_cvarZMGroanChance.Get()) == 1)
			pVictimPawn->EmitSound("zr.amb.zombie_pain");

		// grenade and molotov knockback
		if (pAttackerPawn->m_iTeamNum() == CS_TEAM_CT && pVictimPawn->m_iTeamNum() == CS_TEAM_T)
		{
			CEntityInstance* pInflictor = pInfo->m_hInflictor.Get();
			const char* pszInflictorClass = pInflictor ? pInflictor->GetClassname() : "";
			// inflictor class from grenade damage is actually hegrenade_projectile
			bool bGrenade = V_strncmp(pszInflictorClass, "hegrenade", 9) == 0;
			bool bInferno = V_strncmp(pszInflictorClass, "inferno", 7) == 0;

			// Molotov/incendiary (classname "inferno") already deals its own native burn damage
			// while a zombie stands in the fire, but didn't ignite them the same lasting way an HE
			// grenade does (IgnitePawn's attached particle + duration, which keeps burning even
			// after they've run out of the flames) - added here too, called repeatedly like the HE
			// case as long as they're taking inferno damage (IgnitePawn already no-ops/just extends
			// the duration if already burning, so repeated calls are fine and expected).
			if (g_cvarZMNapalmGrenades.Get() && (bGrenade || bInferno))
			{
				// Scale burn duration by damage, so nades from farther away burn zombies for less time
				float flDuration = (pInfo->m_flDamage / g_cvarZMNapalmFullDamage.Get()) * g_cvarZMNapalmDuration.Get();
				flDuration = clamp(flDuration, 0.0f, g_cvarZMNapalmDuration.Get());

				// Can't use the same inflictor here as it'll end up calling this again each burn damage tick
				// DMG_BURN makes loud noises so use DMG_FALL instead which is completely silent
				IgnitePawn(pVictimPawn, flDuration, pAttackerPawn, pAttackerPawn, nullptr, DMG_FALL);
			}

			if (bGrenade || bInferno)
				ZM_ApplyKnockbackExplosion((CBaseEntity*)pInflictor, (CCSPlayerPawn*)pVictimPawn, (int)pInfo->m_flDamage, bInferno);
		}
		return false;
	}
}

// Set by zm_give_custom_weapon while it gives an item, so a zombie can be handed one (the headcrab grenade from
// EconomyShopPlugin's zombie shop) even though zombies may otherwise only carry knives
static bool g_bZMGivingCustomWeapon = false;

// can prevent purchasing and picking it up
AcquireResult ZM_Detour_CCSPlayer_ItemServices_CanAcquire(CCSPlayer_ItemServices* pItemServices, CEconItemView* pEconItem)
{
	CCSPlayerPawn* pPawn = pItemServices->GetPawn();

	if (!pPawn)
		return AcquireResult::Allowed;

	const WeaponInfo_t* pWeaponInfo = FindWeaponInfoByItemDefIndex(pEconItem->m_iItemDefinitionIndex);

	if (!pWeaponInfo)
		return AcquireResult::Allowed;

	if (pPawn->m_iTeamNum() == CS_TEAM_T && !g_bZMGivingCustomWeapon && !CCSPlayer_ItemServices::IsAwsProcessing() && V_strncmp(pWeaponInfo->m_pClass, "weapon_knife", 12) && V_strncmp(pWeaponInfo->m_pClass, "weapon_c4", 9))
		return AcquireResult::NotAllowedByTeam;
	if (pPawn->m_iTeamNum() == CS_TEAM_CT && !g_pZRWeaponConfig->FindWeapon(pWeaponInfo->m_pClass))
		return AcquireResult::NotAllowedByProhibition;

	// doesn't guarantee the player will acquire the weapon, it just allows the original function to run
	return AcquireResult::Allowed;
}

bool ZM_Detour_CEntityIdentity_AcceptInput(CEntityIdentity* pThis, CUtlSymbolLarge* pInputName, CEntityInstance* pActivator, CEntityInstance* pCaller, variant_t* value)
{
	const char* inputName = pInputName->String();

	if (!V_strcasecmp(pThis->GetClassname(), "info_map_parameters") && !V_strcasecmp(inputName, "FireWinCondition"))
	{
		switch (value->Get<int>())
		{
			case CSRoundEndReason::TargetBombed:
			case CSRoundEndReason::VIPKilled:
			case CSRoundEndReason::TerroristsEscaped:
			case CSRoundEndReason::TerroristWin:
			case CSRoundEndReason::HostagesNotRescued:
			case CSRoundEndReason::VIPNotEscaped:
			case CSRoundEndReason::CTSurrender:
			case CSRoundEndReason::TerroristsPlanted:
				ZM_FinishRound(CS_TEAM_T);
				return true;
			case CSRoundEndReason::VIPEscaped:
			case CSRoundEndReason::CTStoppedEscape:
			case CSRoundEndReason::TerroristsStopped:
			case CSRoundEndReason::BombDefused:
			case CSRoundEndReason::CTWin:
			case CSRoundEndReason::HostagesRescued:
			case CSRoundEndReason::TargetSaved:
			case CSRoundEndReason::TerroristsNotEscaped:
			case CSRoundEndReason::TerroristsSurrender:
			case CSRoundEndReason::CTsReachedHostage:
				ZM_FinishRound(CS_TEAM_CT);
				return true;
			// This would allow maps to mess with timeleft, so we're actually just going to block it entirely
			case CSRoundEndReason::GameStart:
				return false;
			case CSRoundEndReason::Draw:
			default:
				ZM_FinishRound(CS_TEAM_NONE);
				return true;
		}
	}

	if (!g_hRespawnToggler.IsValid())
		return true;

	CBaseEntity* relay = g_hRespawnToggler.Get();

	// Must be an input into our zr_toggle_respawn relay
	if (!relay || pThis != relay->m_pEntity)
		return true;

	if (!V_strcasecmp(inputName, "Trigger"))
		ZM_ToggleRespawn();
	else if (!V_strcasecmp(inputName, "Enable") && !g_bRespawnEnabled)
		ZM_ToggleRespawn(true, true);
	else if (!V_strcasecmp(inputName, "Disable") && g_bRespawnEnabled)
		ZM_ToggleRespawn(true, false);
	else
		return true;

	ClientPrintAll(HUD_PRINTTALK, ZM_PREFIX "Respawning is %s!", g_bRespawnEnabled ? "enabled" : "disabled");
	return true;
}

void ZM_SpawnPlayer(CCSPlayerController* pController)
{
	pController->ChangeTeam(g_ZMRoundState == EZMRoundState::POST_INFECTION ? CS_TEAM_T : CS_TEAM_CT);

	// Make sure the round ends if spawning into an empty server
	if (!ZM_IsTeamAlive(CS_TEAM_CT) && !ZM_IsTeamAlive(CS_TEAM_T) && g_ZMRoundState != EZMRoundState::ROUND_END)
	{
		if (!g_pGameRules)
			return;

		g_pGameRules->TerminateRound(1.0f, CSRoundEndReason::GameStart);
		g_ZMRoundState = EZMRoundState::ROUND_END;
		return;
	}

	CHandle<CCSPlayerController> handle = pController->GetHandle();
	CTimer::Create(2.0f, TIMERFLAG_MAP | TIMERFLAG_ROUND, [handle]() {
		CCSPlayerController* pController = (CCSPlayerController*)handle.Get();
		if (!pController || !g_bRespawnEnabled || pController->m_iTeamNum < CS_TEAM_T)
			return -1.0f;
		pController->Respawn();
		return -1.0f;
	});
}

void ZM_Hook_ClientPutInServer(CPlayerSlot slot, char const* pszName, int type, uint64 xuid)
{
	CCSPlayerController* pController = CCSPlayerController::FromSlot(slot);
	if (!pController)
		return;

	ZEPlayer* pPlayer = pController->GetZEPlayer();
	if (pPlayer)
	{
		pPlayer->SetHitsFromZombies(0);
		pPlayer->SetHumanTeleUsages(0);
		pPlayer->SetZombieTeleUsages(0);
		pPlayer->SetFrozen(false);
	}

	ZM_SpawnPlayer(pController);
}

void ZM_Hook_ClientCommand_JoinTeam(CPlayerSlot slot, const CCommand& args)
{
	CCSPlayerController* pController = CCSPlayerController::FromSlot(slot);
	if (!pController)
		return;

	// Spectator is disabled in ZombieMod: any team-menu choice (including "jointeam 1") puts a player
	// who isn't playing yet into the game, and is ignored for players already on a team. This used to
	// spawn only players already in spectator, so an unassigned player (team 0) clicking CT/T got
	// nothing and could only pick Spectator.
	if (pController->m_iTeamNum < CS_TEAM_T)
		ZM_SpawnPlayer(pController);
}

void ZM_OnPlayerTakeDamage(CCSPlayerPawn* pVictimPawn, const CTakeDamageInfo* pInfo, const float damage)
{
	// bullet & knife only
	if ((!(pInfo->m_bitsDamageType & DMG_BULLET) && !(pInfo->m_bitsDamageType & DMG_SLASH)) || !pInfo->m_pTrace || !pInfo->m_pTrace->m_pHitbox)
		return;

	const auto pVictimController = reinterpret_cast<CCSPlayerController*>(pVictimPawn->GetController());
	if (!pVictimController || !pVictimController->IsConnected())
		return;

	if (!pInfo->m_AttackerInfo.m_bIsPawn)
		return;

	const auto pKillerPawn = pInfo->m_AttackerInfo.m_hAttackerPawn.Get();
	if (!pKillerPawn || !pKillerPawn->IsPawn()) // I don't know why this maybe non-pawn entity??
		return;

	const auto pAbility = pInfo->m_hAbility.Get();
	if (!pAbility)
		return;

	const char* pszWeapon = pAbility->GetClassname();

	if (!V_strncasecmp(pszWeapon, "weapon_", 7))
		pszWeapon = reinterpret_cast<CBasePlayerWeapon*>(pAbility)->GetWeaponClassname();

	if (pKillerPawn->m_iTeamNum() == CS_TEAM_CT && pVictimPawn->m_iTeamNum() == CS_TEAM_T)
	{
		auto flClassKnockback = 1.0f;
		float flCashScale = g_cvarZMDamageCashScale.Get();

		if (flCashScale > 0)
		{
			const auto pKillerController = pKillerPawn->GetOriginalController();
			int money = pKillerController->m_pInGameMoneyServices->m_iAccount;
			pKillerController->m_pInGameMoneyServices->m_iAccount = money + (damage * flCashScale);
		}

		if (pVictimController->GetZEPlayer())
		{
			std::shared_ptr<ZRClass> activeClass = pVictimController->GetZEPlayer()->GetActiveZRClass();

			if (activeClass && activeClass->iTeam == CS_TEAM_T)
				flClassKnockback = static_pointer_cast<ZRZombieClass>(activeClass)->flKnockback;
		}

		ZM_ApplyKnockback(pKillerPawn, pVictimPawn, damage, pszWeapon, pInfo->m_pTrace->m_pHitbox->m_nGroupId, flClassKnockback);
	}
}

void ZM_OnPlayerDeath(IGameEvent* pEvent)
{
	// fake player_death, don't need to respawn or check win condition
	if (pEvent->GetBool("infected"))
		return;

	CCSPlayerController* pVictimController = (CCSPlayerController*)pEvent->GetPlayerController("userid");
	if (!pVictimController)
		return;
	CCSPlayerPawn* pVictimPawn = (CCSPlayerPawn*)pVictimController->GetPawn();
	if (!pVictimPawn)
		return;

	ZM_CheckTeamWinConditions(pVictimPawn->m_iTeamNum() == CS_TEAM_T ? CS_TEAM_CT : CS_TEAM_T);

	if (pVictimPawn->m_iTeamNum() == CS_TEAM_T && g_ZMRoundState == EZMRoundState::POST_INFECTION)
		pVictimPawn->EmitSound("zr.amb.zombie_die");

	// respawn player
	CHandle<CCSPlayerController> handle = pVictimController->GetHandle();
	CTimer::Create(g_cvarZMRespawnDelay.Get() < 0.0f ? 2.0f : g_cvarZMRespawnDelay.Get(), TIMERFLAG_MAP | TIMERFLAG_ROUND, [handle]() {
		CCSPlayerController* pController = (CCSPlayerController*)handle.Get();
		if (!pController || !g_bRespawnEnabled || pController->m_iTeamNum < CS_TEAM_T)
			return -1.0f;
		pController->Respawn();
		return -1.0f;
	});
}

void ZM_OnRoundFreezeEnd(IGameEvent* pEvent)
{
	ZM_StartInitialCountdown();
}

// there is probably a better way to check when time is running out...
void ZM_OnRoundTimeWarning(IGameEvent* pEvent)
{
	CTimer::Create(10.0, TIMERFLAG_MAP | TIMERFLAG_ROUND, []() {
		if (g_ZMRoundState == EZMRoundState::ROUND_END)
			return -1.0f;
		ZM_EndRound(g_cvarZMDefaultWinnerTeam.Get());
		return -1.0f;
	});
}

// check whether players on a team are all dead
bool ZM_IsTeamAlive(int iTeamNum)
{
	CCSPlayerPawn* pPawn = nullptr;
	while (nullptr != (pPawn = (CCSPlayerPawn*)UTIL_FindEntityByClassname(pPawn, "player")))
	{
		if (!pPawn->IsAlive())
			continue;

		if (pPawn->m_iTeamNum() == iTeamNum)
			return true;
	}
	return false;
}

// check whether a team has won the round, if so, end the round and incre score
bool ZM_CheckTeamWinConditions(int iTeamNum)
{
	if (g_ZMRoundState == EZMRoundState::ROUND_END || (iTeamNum == CS_TEAM_CT && g_bRespawnEnabled) || (iTeamNum != CS_TEAM_T && iTeamNum != CS_TEAM_CT))
		return false;

	// check the opposite team
	if (ZM_IsTeamAlive(iTeamNum == CS_TEAM_CT ? CS_TEAM_T : CS_TEAM_CT))
		return false;

	// allow the team to win
	ZM_EndRound(iTeamNum);

	return true;
}

void ZM_EndRound(int iTeamNum)
{
	bool bServerIdle = true;

	if (!GetGlobals() || !g_pGameRules)
		return;

	for (int i = 0; i < GetGlobals()->maxClients; i++)
	{
		ZEPlayer* pPlayer = g_playerManager->GetPlayer(i);

		if (g_cvarZMRunWithBots.Get())
		{
			// Don't skip any players, even bots.
			if (!pPlayer || (!(pPlayer->IsConnected() && pPlayer->IsInGame()) && !pPlayer->IsFakeClient()))
				continue;
		}
		else
		{
			// Only checks for connected real players for activity.
			if (!pPlayer || !pPlayer->IsConnected() || !pPlayer->IsInGame() || pPlayer->IsFakeClient())
				continue;
		}

		bServerIdle = false;
		break;
	}

	// Don't end rounds while the server is idling
	if (bServerIdle)
		return;

	CSRoundEndReason iReason;
	switch (iTeamNum)
	{
		case CS_TEAM_T:
			iReason = CSRoundEndReason::TerroristWin;
			break;
		case CS_TEAM_CT:
			iReason = CSRoundEndReason::CTWin;
			break;
		default:
			iReason = CSRoundEndReason::Draw;
			break;
	}

	static ConVarRefAbstract mp_round_restart_delay("mp_round_restart_delay");
	float flRestartDelay = mp_round_restart_delay.GetFloat();

	g_pGameRules->TerminateRound(flRestartDelay, iReason);
	ZM_FinishRound(iTeamNum);
}

void ZM_FinishRound(int iTeamNum)
{
	g_ZMRoundState = EZMRoundState::ROUND_END;
	ZM_ToggleRespawn(true, false);

	if (iTeamNum == CS_TEAM_CT)
	{
		if (!g_hTeamCT.Get())
		{
			Panic("Cannot find CTeam for CT!\n");
			return;
		}
		g_hTeamCT->m_iScore = g_hTeamCT->m_iScore() + 1;
		if (g_cvarZMHumanWinOverlayParticle.Get().Length() != 0)
		{
			CRecipientFilter filter;
			filter.AddAllPlayers();
			g_hTeamCT->DispatchParticle(g_cvarZMHumanWinOverlayParticle.Get().String(), &filter, PATTACH_MAIN_VIEW);
		}
	}
	else if (iTeamNum == CS_TEAM_T)
	{
		if (!g_hTeamT.Get())
		{
			Panic("Cannot find CTeam for T!\n");
			return;
		}
		g_hTeamT->m_iScore = g_hTeamT->m_iScore() + 1;
		if (g_cvarZMZombieWinOverlayParticle.Get().Length() != 0)
		{
			CRecipientFilter filter;
			filter.AddAllPlayers();
			g_hTeamT->DispatchParticle(g_cvarZMZombieWinOverlayParticle.Get().String(), &filter, PATTACH_MAIN_VIEW);
		}
	}
}

void ZM_CCSPlayer_WeaponServices_EquipWeapon(CCSPlayer_WeaponServices* pWeaponServices, CBasePlayerWeapon* pWeapon)
{
	if (g_cvarZMInfiniteAmmo.Get())
	{
		if (pWeapon && pWeapon->GetWeaponVData() && (pWeapon->GetWeaponVData()->m_GearSlot() == GEAR_SLOT_RIFLE || pWeapon->GetWeaponVData()->m_GearSlot() == GEAR_SLOT_PISTOL))
		{
			int ammo = g_cvarZMInfiniteAmmoTotal.Get();
			pWeapon->GetWeaponVData()->m_nPrimaryReserveAmmoMax() = ammo;
			pWeapon->GetWeaponVData()->m_iMaxClip1() = ammo;
			std::string sAmmo = std::to_string(ammo);
			pWeapon->AcceptInput("SetReserveAmmoAmount", sAmmo.c_str()); // 999 will be automatically clamped to the weapons m_nPrimaryReserveAmmoMax
		}
	}
}

void ZM_PostEventAbstract_SosStartSoundEvent(const uint64* pClients, CNetMessagePB<CMsgSosStartSoundEvent>* pMsg)
{
	static uint32 screamHash;
	static std::set<uint32> soundEventHashes;

	ExecuteOnce(
		screamHash = GetSoundEventHash("zr.amb.scream");
		soundEventHashes.insert(GetSoundEventHash("zr.amb.zombie_die"));
		soundEventHashes.insert(GetSoundEventHash("zr.amb.zombie_pain"));
		soundEventHashes.insert(GetSoundEventHash("zr.amb.zombie_voice_idle")););

	// Filter out people with zsounds disabled from hearing this sound
	if (pMsg->soundevent_hash() == screamHash)
		*(uint64*)pClients &= g_playerManager->GetZSoundsInfectMask();
	else if (soundEventHashes.contains(pMsg->soundevent_hash()))
		*(uint64*)pClients &= g_playerManager->GetZSoundsMask();
}

static void ZM_DrawLaserBetween(const std::vector<Vector>& startPos,
							 const std::vector<Vector>& endPos,
							 float durationSeconds)
{
	const size_t count = std::min(startPos.size(), endPos.size());

	for (size_t i = 0; i < count; ++i)
	{
		auto* beam = CreateEntityByName<CBeam>("env_beam");
		CEntityKeyValues* pKeyValues = new CEntityKeyValues();
		Color col(0, 255, 255);
		pKeyValues->SetString("rendercolor", "0 255 255");
		pKeyValues->SetString("width", "3.0");
		pKeyValues->SetInt("renderamt", 255);
		pKeyValues->SetInt("HDRColorScale", 3);
		pKeyValues->SetInt("spawnflags", 1);
		beam->m_clrRender() = col;
		beam->m_fWidth() = 3.0f;
		beam->m_bTurnedOff() = false;
		beam->m_nBeamFlags() = 512;
		beam->DispatchSpawn(pKeyValues);
		beam->Teleport(&startPos[i], nullptr, nullptr);
		beam->m_vecEndPos() = endPos[i];


		CTimer::Create(durationSeconds, TIMERFLAG_MAP | TIMERFLAG_ROUND, [beam]() {
			if (beam)
				addresses::UTIL_Remove(beam); // or UTIL_Remove(beam)

			return -1.0f;
		});
	}
	
}

void ZM_CheckFrozenPlayers()
{
	if (!g_cvarZMFreezeGrenades.Get() || g_cvarZMFreezeTime.Get() < 1 || g_cvarZMFreezeRadius.Get() < 1)
		return;

	for (int i = 0; i < GetGlobals()->maxClients; i++)
	{
		ZEPlayer* pPlayer = g_playerManager->GetPlayer(i);
		CCSPlayerController* pController = CCSPlayerController::FromSlot(i);

		// If not player, alive or zombie then ignore.
		if (!pPlayer || !pController || (!pPlayer->IsFakeClient() && !pPlayer->IsConnected()) || !pPlayer->IsInGame() || !pController->IsAlive() || pController->m_iTeamNum() != CS_TEAM_T)
			continue;

		if (pPlayer->GetFrozen())
		{
			ZM_FreezePlayer(pPlayer, pController, true);
		}
	}
}

void ZM_FreezePlayer(ZEPlayer* pPlayer, CCSPlayerController* pController, bool freeze)
{
	auto velocity = pController->m_vecAbsVelocity();
	CCSPlayerPawn* pPawn = (CCSPlayerPawn*)pController->GetPawn();
	if (!pPawn)
		return;

	if (freeze)
	{
		// Zero, not a huge sentinel value - MOVETYPE_NONE already fully blocks translation
		// regardless of velocity, but the animation/locomotion state machine that drives footstep
		// sounds reads this same velocity independently of MoveType, so a large magnitude here kept
		// it blending into a running animation (and firing footstep sounds) even while the player
		// visibly stood frozen in place.
		velocity.x = 0;
		velocity.y = 0;
		velocity.z = 0;

		pPawn->SetAbsVelocity(velocity);
		pPawn->m_vecAbsVelocity() = velocity;
		pPawn->m_flFriction(999999.0f);
		pPawn->SetMoveType(MoveType_t::MOVETYPE_NONE);
		pPawn->m_bTakesDamage(false);
	}
	else
	{
		velocity.x = 1;
		velocity.y = 1;
		velocity.z = 1;

		pPawn->SetAbsVelocity(velocity);
		pPawn->m_vecAbsVelocity() = velocity;
		pPawn->m_flFriction(1.0f);
		pPawn->SetMoveType(MoveType_t::MOVETYPE_WALK);
		pPawn->m_bTakesDamage(true);
	}
}

// Radius freeze effect shared by both a natural decoy detonation (ZM_DecoyExploded, fired from
// the native "decoy_started" game event) and an immediate manual detonation on player touch
// (zm_detonate_freeze_grenade, called from EconomyShopPlugin so the grenade doesn't sit there
// bouncing off the player until its native fuse timer runs out).
static void ZM_TriggerFreezeExplosion(const Vector& vec)
{
	if (!g_cvarZMFreezeGrenades.Get() || g_cvarZMFreezeTime.Get() < 1 || g_cvarZMFreezeRadius.Get() < 1)
		return;

	SphereEntity sphereEntity(vec, g_cvarZMFreezeRadius.Get());

	if (g_cvarZMFreezeLaser.Get())
		ZM_DrawLaserBetween(sphereEntity.CircleInnerPoints(), sphereEntity.CircleOuterPoints(), g_cvarZMFreezeTime.Get());

	for (int i = 0; i < GetGlobals()->maxClients; i++)
	{
		ZEPlayer* pPlayer = g_playerManager->GetPlayer(i);
		CCSPlayerController* pController = CCSPlayerController::FromSlot(i);

		if (!pPlayer || !pController)
			continue;

		// If not player, alive or zombie then ignore.
		if ((!pPlayer->IsFakeClient() && !pPlayer->IsConnected()) || !pPlayer->IsInGame() || !pController->IsAlive() || pController->m_iTeamNum() != CS_TEAM_T)
			continue;

		auto pPawn = pController->GetPawn();
		if (!pPawn)
			continue;

		auto origin = pPawn->GetAbsOrigin();
		if (sphereEntity.CollidesWithPoint(origin))
		{
			pPlayer->SetFrozen(true);

			// Visual: encase the frozen zombie in the ZMBIO ice cube prop (follows them while
			// frozen), removed again the moment they thaw out.
			CBaseModelEntity* pIceCube = CreateEntityByName<CBaseModelEntity>("prop_dynamic");
			CEntityKeyValues* pIceCubeKeyValues = new CEntityKeyValues();
			pIceCubeKeyValues->SetString("model", "weapons/models/net4all/freeze_grenade/ice_cube/ice_cube.vmdl");
			pIceCube->DispatchSpawn(pIceCubeKeyValues);
			pIceCube->Teleport(&origin, nullptr, nullptr);
			pIceCube->AcceptInput("FollowEntity", "!activator", pPawn);

			CHandle<CBaseModelEntity> hIceCube(pIceCube);

			CTimer::Create(g_cvarZMFreezeTime.Get(), TIMERFLAG_MAP | TIMERFLAG_ROUND, [pPlayer, pController, hIceCube]() {
				if (pPlayer && pController)
				{
					pPlayer->SetFrozen(false);
					ZM_FreezePlayer(pPlayer, pController, false);
				}

				CBaseModelEntity* pIceCube = hIceCube.Get();
				if (pIceCube)
				{
					// Shatter into the model's own fracture pieces instead of just vanishing
					pIceCube->AcceptInput("Break");

					CTimer::Create(0.3f, TIMERFLAG_MAP | TIMERFLAG_ROUND, [hIceCube]() {
						CBaseModelEntity* pIceCube = hIceCube.Get();
						if (pIceCube)
							pIceCube->Remove();

						return -1.0f;
					});
				}

				return -1.0f;
			});
		}

	}
}

void ZM_DecoyExploded(IGameEvent* pEvent)
{
	if (!g_cvarZMFreezeGrenades.Get() || g_cvarZMFreezeTime.Get() < 1 || g_cvarZMFreezeRadius.Get() < 1)
		return;

	float x = pEvent->GetFloat("x");
	float y = pEvent->GetFloat("y");
	float z = pEvent->GetFloat("z");

	Vector vec(x, y, z);

	auto decoy = g_pEntitySystem->GetEntityInstance(pEvent->GetEntityIndex("entityid"));

	CBaseEntity* pDecoyEnt = (CBaseEntity*)decoy;
	if (pDecoyEnt)
	{
		CRecipientFilter filter;
		filter.AddAllPlayers();
		pDecoyEnt->DispatchParticle("particles/liroy_particles/explosion_freeze_core.vpcf", &filter, PATTACH_ABSORIGIN);
	}

	// The ZMBIO freeze sound is handled from EconomyShopPlugin (EventDecoyStarted) instead of
	// here - guessing at the ZMBIO addon's compiled sound event name is much faster to iterate
	// on from C# (just rebuild the plugin) than from here (full CS2Fixes rebuild + redeploy).

	addresses::UTIL_Remove(decoy);

	ZM_TriggerFreezeExplosion(vec);
}

// Immediately detonates a freeze grenade projectile in place, doing the same particle + freeze
// effect as a natural detonation (ZM_DecoyExploded) - used by EconomyShopPlugin to detonate on
// player touch instead of letting the grenade keep bouncing until its native fuse timer runs out.
CON_COMMAND_F(zm_detonate_freeze_grenade, "<entity_index> - Immediately detonate a freeze grenade projectile", FCVAR_SPONLY | FCVAR_LINKED_CONCOMMAND)
{
	if (args.ArgC() < 2)
	{
		ConMsg("zm_detonate_freeze_grenade: usage: zm_detonate_freeze_grenade <entity_index>\n");
		return;
	}

	int iIndex = V_StringToInt32(args[1], -1);
	if (iIndex < 0)
	{
		ConMsg("zm_detonate_freeze_grenade: invalid entity_index '%s'\n", args[1]);
		return;
	}

	CBaseEntity* pDecoyEnt = (CBaseEntity*)g_pEntitySystem->GetEntityInstance(CEntityIndex(iIndex));
	if (!pDecoyEnt)
	{
		ConMsg("zm_detonate_freeze_grenade: no entity at index %d\n", iIndex);
		return;
	}

	Vector vec = pDecoyEnt->GetAbsOrigin();

	CRecipientFilter filter;
	filter.AddAllPlayers();
	pDecoyEnt->DispatchParticle("particles/liroy_particles/explosion_freeze_core.vpcf", &filter, PATTACH_ABSORIGIN);

	addresses::UTIL_Remove(pDecoyEnt);

	ZM_TriggerFreezeExplosion(vec);
}

CON_COMMAND_CHAT(zmsounds, "- Toggle zombie sounds")
{
	if (!player)
	{
		ClientPrint(player, HUD_PRINTCONSOLE, ZM_PREFIX "You cannot use this command from the server console.");
		return;
	}

	int iPlayer = player->GetPlayerSlot();
	EZSoundsType state = g_playerManager->GetPlayerZSoundsMode(iPlayer);

	if (state == EZSoundsType::ON)
	{
		state = EZSoundsType::INFECT_ONLY;
		ClientPrint(player, HUD_PRINTTALK, ZM_PREFIX "Zombie sounds\x04 enabled\x10 (Infect sounds only).");
	}
	else if (state == EZSoundsType::INFECT_ONLY)
	{
		state = EZSoundsType::OFF;
		ClientPrint(player, HUD_PRINTTALK, ZM_PREFIX "Zombie sounds\x07 disabled.");
	}
	else if (state == EZSoundsType::OFF)
	{
		state = EZSoundsType::ON;
		ClientPrint(player, HUD_PRINTTALK, ZM_PREFIX "Zombie sounds\x04 enabled.");
	}

	g_playerManager->SetPlayerZSounds(iPlayer, state);
}

void ConVarZMEnableChange(CConVar<bool>* cvar, CSplitScreenSlot nSlot, const bool* pNewValue, const bool* pOldValue)
{
	const char* message = "Cannot enable ZombieMod and Zombie:Reborn enabled at the same time.\n";

	if (!V_strcmp(cvar->GetName(), g_cvarZMEnable.GetName()))
	{
		if (*pNewValue == true && g_cvarEnableZR.Get())
		{
			cvar->Set(false);
			Message(message);
			return;
		}
	}

	if (!V_strcmp(cvar->GetName(), g_cvarEnableZR.GetName()))
	{
		if (*pNewValue == true && g_cvarZMEnable.Get())
		{
			cvar->Set(false);
			Message(message);
			return;
		}
	}
}

CON_COMMAND_CHAT(zmtele, "- Teleport to spawn")
{
	// Silently return so the command is completely hidden
	if (!g_cvarZMEnable.Get())
		return;

	if (!player)
	{
		ClientPrint(player, HUD_PRINTCONSOLE, ZM_PREFIX "You cannot use this command from the server console.");
		return;
	}

	// Check if command is enabled for humans
	if (!g_cvarZMZteleHuman.Get() && player->m_iTeamNum() == CS_TEAM_CT)
	{
		ClientPrint(player, HUD_PRINTTALK, ZM_PREFIX "You cannot use this command as a human.");
		return;
	}

	// Check if command is enabled for zombies
	if (!g_cvarZMZteleZombie.Get() && player->m_iTeamNum() == CS_TEAM_T)
	{
		ClientPrint(player, HUD_PRINTTALK, ZM_PREFIX "You cannot use this command as a zombie.");
		return;
	}

	if (g_cvarZMZteleHuman.Get() && player->m_iTeamNum() == CS_TEAM_CT)
	{
		if (g_cvarZMTeleHumanBefore.Get() && !g_cvarZMTeleHumanAfter.Get() && g_ZMRoundState == EZMRoundState::POST_INFECTION)
		{
			ClientPrint(player, HUD_PRINTTALK, ZM_PREFIX "You can only use this command as a human before a zombie has been chosen.");
			return;
		}
		if (!g_cvarZMTeleHumanBefore.Get() && g_cvarZMTeleHumanAfter.Get() && g_ZMRoundState != EZMRoundState::POST_INFECTION)
		{
			ClientPrint(player, HUD_PRINTTALK, ZM_PREFIX "You can only use this command as a human after a zombie has been chosen.");
			return;
		}
	}

	std::vector<SpawnPoint*> spawns = ZM_GetSpawns();
	if (!spawns.size())
	{
		ClientPrint(player, HUD_PRINTTALK, ZM_PREFIX "There are no spawns!");
		return;
	}

	// Pick and get random spawnpoint
	int randomindex = rand() % spawns.size();
	CHandle<SpawnPoint> spawnHandle = spawns[randomindex]->GetHandle();

	// Here's where the mess starts
	CBasePlayerPawn* pPawn = player->GetPawn();

	if (!pPawn)
		return;

	if (!pPawn->IsAlive())
	{
		ClientPrint(player, HUD_PRINTTALK, ZM_PREFIX "You cannot teleport when dead!");
		return;
	}

	int iSlot = player->GetPlayerSlot();
	ZEPlayer* pPlayer = g_playerManager->GetPlayer(iSlot);
	if (!pPlayer)
	{
		Message("Engine failed to find ZEPlayer for ztele");
		return;
	}

	if (player->m_iTeamNum() == CS_TEAM_CT && pPlayer->GetHumanTeleUsages() >= g_cvarZMTeleMaxHuman.Get())
	{
		ClientPrint(player, HUD_PRINTTALK, ZM_PREFIX "You have already teleported this round more than the maximum allowed number of times for a human (%d)!", g_cvarZMTeleMaxHuman.Get());
		return;
	}

	if (player->m_iTeamNum() == CS_TEAM_T && pPlayer->GetZombieTeleUsages() >= g_cvarZMTeleMaxZombie.Get())
	{
		ClientPrint(player, HUD_PRINTTALK, ZM_PREFIX "You have already teleported this round more than the maximum allowed number of times for a zombie (%d)!", g_cvarZMTeleMaxZombie.Get());
		return;
	}

	// Get initial player position so we can do distance check
	Vector initialpos = pPawn->GetAbsOrigin();

	float timeToTele = 0.0f;

	if (!pPlayer->IsInfected())
	{
		pPlayer->SetHumanTeleUsages(pPlayer->GetHumanTeleUsages() + 1);
		timeToTele = g_cvarZMTeleDelayHuman.Get();
	}
	else if (pPlayer->IsInfected())
	{
		pPlayer->SetZombieTeleUsages(pPlayer->GetZombieTeleUsages() + 1);
		timeToTele = g_cvarZMTeleDelayZombie.Get();
	}
	else
	{
		// Should not happen but what if...
		timeToTele = 5.0f;
	}

	ClientPrint(player, HUD_PRINTTALK, ZM_PREFIX "Teleporting to spawn in %.2f seconds.", timeToTele);

	CHandle<CCSPlayerPawn> pawnHandle = pPawn->GetHandle();

	CTimer::Create(timeToTele, TIMERFLAG_MAP | TIMERFLAG_ROUND, [spawnHandle, pawnHandle, initialpos]() {
		CCSPlayerPawn* pPawn = pawnHandle.Get();
		SpawnPoint* pSpawn = spawnHandle.Get();

		if (!pPawn || !pSpawn)
			return -1.0f;

		Vector endpos = pPawn->GetAbsOrigin();

		if (initialpos.DistTo(endpos) < g_cvarZMMaxZteleDistance.Get())
		{
			Vector origin = pSpawn->GetAbsOrigin();
			QAngle rotation = pSpawn->GetAbsRotation();

			pPawn->Teleport(&origin, &rotation, nullptr);
			ClientPrint(pPawn->GetOriginalController(), HUD_PRINTTALK, ZM_PREFIX "You have been teleported to spawn.");
		}
		else
		{
			ClientPrint(pPawn->GetOriginalController(), HUD_PRINTTALK, ZM_PREFIX "Teleport failed! You moved too far.");
		}

		return -1.0f;
	});
}

CON_COMMAND_CHAT(zmclass, "<teamname/class name/number> - Find and select your ZM classes")
{
	// Silently return so the command is completely hidden
	if (!g_cvarZMEnable.Get())
		return;

	if (!player)
	{
		ClientPrint(player, HUD_PRINTCONSOLE, ZM_PREFIX "You cannot use this command from the server console.");
		return;
	}

	std::vector<std::shared_ptr<ZRClass>> vecClasses;
	int iSlot = player->GetPlayerSlot();
	bool bListingZombie = true;
	bool bListingHuman = true;

	if (args.ArgC() > 1)
	{
		bListingZombie = !V_strcasecmp(args[1], "zombie") || !V_strcasecmp(args[1], "zm") || !V_strcasecmp(args[1], "z");
		bListingHuman = !V_strcasecmp(args[1], "human") || !V_strcasecmp(args[1], "hm") || !V_strcasecmp(args[1], "h");
	}

	g_pZRPlayerClassManager->GetZRClassList(CS_TEAM_NONE, vecClasses, player);

	if (bListingZombie || bListingHuman)
	{
		for (int team = CS_TEAM_T; team <= CS_TEAM_CT; team++)
		{
			if ((team == CS_TEAM_T && !bListingZombie) || (team == CS_TEAM_CT && !bListingHuman))
				continue;

			const char* sTeamName = team == CS_TEAM_CT ? "Human" : "Zombie";
			const char* sCurrentClass = g_pUserPreferencesSystem->GetPreference(iSlot, team == CS_TEAM_CT ? HUMAN_CLASS_KEY_NAME : ZOMBIE_CLASS_KEY_NAME);

			if (sCurrentClass[0] != '\0')
				ClientPrint(player, HUD_PRINTTALK, ZM_PREFIX "Your current %s class is: \x10%s\x1. Available classes:", sTeamName, sCurrentClass);
			else
				ClientPrint(player, HUD_PRINTTALK, ZM_PREFIX "Available %s classes:", sTeamName);

			for (int i = 0; i < vecClasses.size(); i++)
				if (vecClasses[i]->iTeam == team)
					ClientPrint(player, HUD_PRINTTALK, "%i. %s", i + 1, vecClasses[i]->szClassName.c_str());
		}

		ClientPrint(player, HUD_PRINTTALK, ZM_PREFIX "Select a class using \x2!zclass <class name/number>");
		return;
	}

	for (int i = 0; i < vecClasses.size(); i++)
	{
		const char* sClassName = vecClasses[i]->szClassName.c_str();
		bool bClassMatches = !V_stricmp(sClassName, args[1]) || (V_StringToInt32(args[1], -1, NULL, NULL, PARSING_FLAG_SKIP_WARNING) - 1) == i;
		std::shared_ptr<ZRClass> pClass = vecClasses[i];

		if (bClassMatches)
		{
			ClientPrint(player, HUD_PRINTTALK, ZM_PREFIX "Your %s class is now set to \x10%s\x1.", pClass->iTeam == CS_TEAM_CT ? "Human" : "Zombie", sClassName);
			g_pUserPreferencesSystem->SetPreference(iSlot, pClass->iTeam == CS_TEAM_CT ? HUMAN_CLASS_KEY_NAME : ZOMBIE_CLASS_KEY_NAME, sClassName);
			return;
		}
	}

	ClientPrint(player, HUD_PRINTTALK, ZM_PREFIX "No available classes matched \x10%s\x1.", args[1]);
}

CON_COMMAND_CHAT_FLAGS(zminfect, "- Infect a player", ADMFLAG_GENERIC)
{
	// Silently return so the command is completely hidden
	if (!g_cvarZMEnable.Get())
		return;

	if (args.ArgC() < 2)
	{
		ClientPrint(player, HUD_PRINTTALK, ZM_PREFIX "Usage: !infect <name>");
		return;
	}

	if (g_ZMRoundState == EZMRoundState::ROUND_END)
	{
		ClientPrint(player, HUD_PRINTTALK, ZM_PREFIX "The round is already over!");
		return;
	}

	int iNumClients = 0;
	int pSlots[MAXPLAYERS];
	ETargetType nType;

	if (!g_playerManager->CanTargetPlayers(player, args[1], iNumClients, pSlots, NO_TERRORIST | NO_DEAD, nType))
		return;

	std::string strCommandPlayerName = player ? player->GetPlayerName() : CONSOLE_NAME;
	std::vector<SpawnPoint*> spawns = ZM_GetSpawns();

	if (g_cvarZMInfectSpawnType.Get() == (int)EZMSpawnType::ZM_RESPAWN && !spawns.size())
	{
		ClientPrint(player, HUD_PRINTTALK, ZM_PREFIX "There are no spawns!");
		return;
	}

	for (int i = 0; i < iNumClients; i++)
	{
		CCSPlayerController* pTarget = CCSPlayerController::FromSlot(pSlots[i]);
		CCSPlayerPawn* pPawn = (CCSPlayerPawn*)pTarget->GetPawn();

		if (g_ZMRoundState == EZMRoundState::ROUND_START)
			ZM_InfectMotherZombie(pTarget, spawns);
		else
			ZM_Infect(pTarget, pTarget, true);

		if (iNumClients == 1)
			PrintSingleAdminAction(strCommandPlayerName, pTarget->GetPlayerName(), "infected", g_ZMRoundState == EZMRoundState::ROUND_START ? " as a mother zombie" : "", ZM_PREFIX);
	}
	if (iNumClients > 1)
		PrintMultiAdminAction(nType, strCommandPlayerName, "infected", g_ZMRoundState == EZMRoundState::ROUND_START ? " as mother zombies" : "", ZM_PREFIX);

	// Note we skip MZ immunity when first infection is manually triggered
	if (g_ZMRoundState == EZMRoundState::ROUND_START)
	{
		if (g_cvarZMRespawnDelay.Get() < 0.0f)
			g_bRespawnEnabled = false;

		g_ZMRoundState = EZMRoundState::POST_INFECTION;
	}
}

CON_COMMAND_CHAT_FLAGS(zmrevive, "- Revive a player", ADMFLAG_GENERIC)
{
	// Silently return so the command is completely hidden
	if (!g_cvarZMEnable.Get())
		return;

	if (args.ArgC() < 2)
	{
		ClientPrint(player, HUD_PRINTTALK, ZM_PREFIX "Usage: !revive <name>");
		return;
	}

	if (g_ZMRoundState != EZMRoundState::POST_INFECTION)
	{
		ClientPrint(player, HUD_PRINTTALK, ZM_PREFIX "A round is not ongoing!");
		return;
	}

	int iNumClients = 0;
	int pSlots[MAXPLAYERS];
	ETargetType nType;

	if (!g_playerManager->CanTargetPlayers(player, args[1], iNumClients, pSlots, NO_DEAD | NO_COUNTER_TERRORIST, nType))
		return;

	std::string strCommandPlayerName = player ? player->GetPlayerName() : CONSOLE_NAME;

	for (int i = 0; i < iNumClients; i++)
	{
		CCSPlayerController* pTarget = CCSPlayerController::FromSlot(pSlots[i]);
		CCSPlayerPawn* pPawn = (CCSPlayerPawn*)pTarget->GetPawn();

		if (!pPawn)
			continue;

		ZM_Cure(pTarget);
		ZM_StripAndGiveKnife(pPawn);

		if (iNumClients == 1)
			PrintSingleAdminAction(strCommandPlayerName, pTarget->GetPlayerName(), "revived", "", ZM_PREFIX);
	}
	if (iNumClients > 1)
		PrintMultiAdminAction(nType, strCommandPlayerName, "revived", "", ZM_PREFIX);
}

// Lets external plugins (e.g. EconomyShopPlugin's LaserMine) kill a player via real attacker
// damage instead of CommitSuicide(), so the kill goes through the normal damage/death pipeline
// with proper attacker attribution (kill feed, scoreboard, on-kill rewards). Server console only
// (no FCVAR_CLIENT_CAN_EXECUTE) so a player can't invoke it against someone else from their own
// client console.
CON_COMMAND_F(zm_mine_kill, "<victim_userid> <owner_userid> - Kill a player, attributing the kill to another player", FCVAR_SPONLY | FCVAR_LINKED_CONCOMMAND)
{
	if (args.ArgC() < 3)
		return;

	CCSPlayerController* pVictim = CCSPlayerController::FromSlot(g_playerManager->GetSlotFromUserId(V_StringToUint16(args[1], 0)).Get());
	CCSPlayerPawn* pVictimPawn = pVictim ? pVictim->GetPlayerPawn() : nullptr;

	if (!pVictimPawn || !pVictimPawn->IsAlive())
		return;

	// World entity - used as the inflictor so the kill feed weapon icon isn't the owner's
	// currently held weapon. The owner is still credited as the attacker (kill feed name,
	// scoreboard, on-kill rewards) regardless of what the inflictor is.
	CBaseEntity* pWorld = (CBaseEntity*)g_pEntitySystem->GetEntityInstance(CEntityIndex(0));
	CBaseEntity* pAttacker = pWorld;

	CCSPlayerController* pOwner = CCSPlayerController::FromSlot(g_playerManager->GetSlotFromUserId(V_StringToUint16(args[2], 0)).Get());
	CCSPlayerPawn* pOwnerPawn = pOwner ? pOwner->GetPlayerPawn() : nullptr;

	if (pOwnerPawn && pOwnerPawn->IsAlive())
		pAttacker = pOwnerPawn;

	// Spawn a real "inferno" entity so the kill feed shows the fire/molotov icon - the icon is
	// resolved from the inflictor's classname (same check this file already does for molotov
	// knockback: V_strncmp(pszInflictorClass, "inferno", 7)). It's used for a single hit and
	// removed again immediately below, before returning control to the engine, so it never gets
	// a chance to Think() and actually spread fire or damage anyone on its own.
	CBaseEntity* pInferno = CreateEntityByName("inferno");
	CBaseEntity* pInflictor = pWorld;

	if (pInferno)
	{
		pInferno->DispatchSpawn();
		pInflictor = pInferno;
	}

	CTakeDamageInfo info(pInflictor, pAttacker, nullptr, 99999.0f, DMG_BURN);
	pVictimPawn->TakeDamage(info);

	if (pInferno)
		pInferno->Remove();
}

// For EconomyShopPlugin's headcrab grenade: the headcrab that reaches a human infects them, credited to the zombie
// who threw it (themselves when that zombie is gone or no longer a zombie), the same way a knife infection is.
CON_COMMAND_F(zm_infect_player, "<victim_userid> [attacker_userid] - Infect a human, crediting a zombie", FCVAR_SPONLY | FCVAR_LINKED_CONCOMMAND)
{
	if (args.ArgC() < 2)
	{
		ConMsg("zm_infect_player: usage: zm_infect_player <victim_userid> [attacker_userid]\n");
		return;
	}

	CCSPlayerController* pVictim = CCSPlayerController::FromSlot(g_playerManager->GetSlotFromUserId(V_StringToUint16(args[1], 0)).Get());
	CCSPlayerPawn* pVictimPawn = pVictim ? pVictim->GetPlayerPawn() : nullptr;
	if (!pVictimPawn || !pVictimPawn->IsAlive() || pVictim->m_iTeamNum() != CS_TEAM_CT)
		return;

	CCSPlayerController* pAttacker = args.ArgC() >= 3 ? CCSPlayerController::FromSlot(g_playerManager->GetSlotFromUserId(V_StringToUint16(args[2], 0)).Get()) : nullptr;
	if (!pAttacker || pAttacker->m_iTeamNum() != CS_TEAM_T || !pAttacker->GetZEPlayer())
		pAttacker = pVictim;

	ZM_Infect(pAttacker, pVictim, false);
}

// For EconomyShopPlugin's Antidote: a zombie turns back into a human, the same as the zmrevive admin command
// (ZM_Cure + ZM_StripAndGiveKnife) but without its admin line in chat.
CON_COMMAND_F(zm_cure_player, "<userid> - Turn a zombie back into a human, silently", FCVAR_SPONLY | FCVAR_LINKED_CONCOMMAND)
{
	if (args.ArgC() < 2 || g_ZMRoundState != EZMRoundState::POST_INFECTION)
		return;

	CCSPlayerController* pTarget = CCSPlayerController::FromSlot(g_playerManager->GetSlotFromUserId(V_StringToUint16(args[1], 0)).Get());
	CCSPlayerPawn* pPawn = pTarget ? pTarget->GetPlayerPawn() : nullptr;
	if (!pPawn || !pPawn->IsAlive() || pTarget->m_iTeamNum() != CS_TEAM_T)
		return;

	ZM_Cure(pTarget);
	ZM_StripAndGiveKnife(pPawn);
}

// EconomyShopPlugin's own HUD hides CS2's weapon selection (m_iHideHUD), which makes the client ignore slot1..., so
// the plugin switches weapons itself on the players' css_N binds
CON_COMMAND_F(zm_select_weapon, "<userid> <weapon entindex> - Switch a player to one of their own weapons", FCVAR_SPONLY | FCVAR_LINKED_CONCOMMAND)
{
	if (args.ArgC() < 3)
		return;

	CCSPlayerController* pTarget = CCSPlayerController::FromSlot(g_playerManager->GetSlotFromUserId(V_StringToUint16(args[1], 0)).Get());
	CCSPlayerPawn* pPawn = pTarget ? pTarget->GetPlayerPawn() : nullptr;
	CCSPlayer_WeaponServices* pWeaponServices = pPawn ? pPawn->m_pWeaponServices() : nullptr;
	if (!pWeaponServices || !pPawn->IsAlive())
		return;

	int iEntIndex = V_StringToInt32(args[2], -1);
	CUtlVector<CHandle<CBasePlayerWeapon>>* weapons = pWeaponServices->m_hMyWeapons();

	FOR_EACH_VEC(*weapons, i)
	{
		CBasePlayerWeapon* pWeapon = (*weapons)[i].Get();

		if (pWeapon && pWeapon->entindex() == iEntIndex)
		{
			pWeaponServices->SelectItem(pWeapon);
			return;
		}
	}
}

// Same attacker-attribution pattern as zm_mine_kill above, but for a specific (non-lethal) damage
// amount - used by EconomyShopPlugin's zombie class abilities (e.g. Spitter's acid spit) so hits
// go through the real CTakeDamageInfo/TakeDamage path (kill feed, on-kill rewards if it finishes
// them off) instead of a plugin-side health edit.
CON_COMMAND_F(zm_deal_damage, "<victim_userid> <attacker_userid> <amount> - Deal damage to a player, attributing it to another player", FCVAR_SPONLY | FCVAR_LINKED_CONCOMMAND)
{
	if (args.ArgC() < 4)
		return;

	CCSPlayerController* pVictim = CCSPlayerController::FromSlot(g_playerManager->GetSlotFromUserId(V_StringToUint16(args[1], 0)).Get());
	CCSPlayerPawn* pVictimPawn = pVictim ? pVictim->GetPlayerPawn() : nullptr;

	if (!pVictimPawn || !pVictimPawn->IsAlive())
		return;

	CBaseEntity* pWorld = (CBaseEntity*)g_pEntitySystem->GetEntityInstance(CEntityIndex(0));
	CBaseEntity* pAttacker = pWorld;

	CCSPlayerController* pOwner = CCSPlayerController::FromSlot(g_playerManager->GetSlotFromUserId(V_StringToUint16(args[2], 0)).Get());
	CCSPlayerPawn* pOwnerPawn = pOwner ? pOwner->GetPlayerPawn() : nullptr;

	if (pOwnerPawn && pOwnerPawn->IsAlive())
		pAttacker = pOwnerPawn;

	float flDamage = V_StringToFloat32(args[3], 0.0f);
	if (flDamage <= 0.0f)
		return;

	CTakeDamageInfo info(pWorld, pAttacker, nullptr, flDamage, DMG_ACID);
	pVictimPawn->TakeDamage(info);
}

// For EconomyShopPlugin's zombie class abilities (e.g. Spitter's acid spit) that want a visible
// effect at a specific world position instead of attached to a player. There's already a
// !particle admin command (commands.cpp) but it's chat-triggered (same FCVAR_LINKED_CONCOMMAND
// issue as c_zmclass - see zm_set_zombie_class above) and, more importantly, never cleans itself
// up - fine for one-off admin debugging, not for something fired repeatedly during a round. This
// one takes an explicit position and removes itself after durationSeconds, same
// CHandle+CTimer-based cleanup pattern as the freeze grenade's ice cube.
CON_COMMAND_F(zm_spawn_particle, "<x> <y> <z> <effect_name> <duration> - Spawn a temporary particle at a position", FCVAR_SPONLY | FCVAR_LINKED_CONCOMMAND)
{
	if (args.ArgC() < 6)
		return;

	Vector origin(V_StringToFloat32(args[1], 0.0f), V_StringToFloat32(args[2], 0.0f), V_StringToFloat32(args[3], 0.0f));

	CParticleSystem* particle = CreateEntityByName<CParticleSystem>("info_particle_system");
	if (!particle)
		return;

	particle->m_bStartActive(true);
	particle->m_iszEffectName(args[4]);
	particle->Teleport(&origin, nullptr, nullptr);
	particle->DispatchSpawn();

	float flDuration = V_StringToFloat32(args[5], 2.0f);
	CHandle<CParticleSystem> hParticle = particle->GetHandle();

	CTimer::Create(flDuration, TIMERFLAG_MAP | TIMERFLAG_ROUND, [hParticle]() {
		CParticleSystem* pParticle = hParticle.Get();
		if (pParticle)
			pParticle->Remove();

		return -1.0f;
	});
}

// For EconomyShopPlugin's Magic Potion (the HE grenade): a trail that flies with the thrown
// hegrenade_projectile. Parented to the entity (no attachment) and removed as soon as the entity is
// gone - a child left behind by a detonated grenade would keep emitting on the spot - or after
// max_duration at the latest.
CON_COMMAND_F(zm_attach_particle, "<entity_index> <effect_name> <max_duration> - Keep a particle on an entity while it exists", FCVAR_SPONLY | FCVAR_LINKED_CONCOMMAND)
{
	if (args.ArgC() < 4)
	{
		ConMsg("zm_attach_particle: usage: zm_attach_particle <entity_index> <effect_name> <max_duration>\n");
		return;
	}

	int iIndex = V_StringToInt32(args[1], -1);
	if (iIndex <= 0 || iIndex >= MAX_EDICTS)
		return;

	CBaseEntity* pEnt = (CBaseEntity*)g_pEntitySystem->GetEntityInstance(CEntityIndex(iIndex));
	if (!pEnt)
		return;

	CParticleSystem* particle = CreateEntityByName<CParticleSystem>("info_particle_system");
	if (!particle)
		return;

	Vector vecOrigin = pEnt->GetAbsOrigin();
	particle->Teleport(&vecOrigin, nullptr, nullptr);
	particle->AcceptInput("SetParent", "!activator", pEnt, nullptr);
	particle->m_bStartActive(true);
	particle->m_iszEffectName(args[2]);
	particle->DispatchSpawn();

	CHandle<CParticleSystem> hParticle = particle->GetHandle();
	CHandle<CBaseEntity> hParent = pEnt->GetHandle();
	auto flRemaining = std::make_shared<float>(V_StringToFloat32(args[3], 10.0f));

	CTimer::Create(0.1f, TIMERFLAG_MAP | TIMERFLAG_ROUND, [hParticle, hParent, flRemaining]() {
		CParticleSystem* pParticle = hParticle.Get();
		if (!pParticle)
			return -1.0f;

		*flRemaining -= 0.1f;
		if (!hParent.Get() || *flRemaining <= 0.0f)
		{
			pParticle->AcceptInput("DestroyImmediately");
			pParticle->Remove();
			return -1.0f;
		}

		return 0.1f;
	});
}

// zm_attach_visual's props by the entity they sit on, for zm_remove_attached_visual
struct AttachedVisual_t
{
	CHandle<CBaseEntity> hParent;
	CHandle<CBaseModelEntity> hProp;
};
std::vector<AttachedVisual_t> g_vecAttachedVisuals;

// For EconomyShopPlugin's Magic Potion: shows a model on a physics entity without touching the entity
// itself. Swapping the thrown hegrenade_projectile's own model (zm_set_entity_model) made the bottle
// jump around along the flight path - the new model's physics replaced the grenade's mid-flight. So
// the projectile keeps its stock model and physics but stops rendering, and a non-solid prop_dynamic
// with the given model is parented to it; the prop goes when the entity does (or after max_duration).
CON_COMMAND_F(zm_attach_visual, "<entity_index> <model_path> <max_duration> - Show a model in place of an entity's own", FCVAR_SPONLY | FCVAR_LINKED_CONCOMMAND)
{
	if (args.ArgC() < 4)
	{
		ConMsg("zm_attach_visual: usage: zm_attach_visual <entity_index> <model_path> <max_duration>\n");
		return;
	}

	int iIndex = V_StringToInt32(args[1], -1);
	if (iIndex <= 0 || iIndex >= MAX_EDICTS)
		return;

	CBaseModelEntity* pEnt = (CBaseModelEntity*)g_pEntitySystem->GetEntityInstance(CEntityIndex(iIndex));
	if (!pEnt)
		return;

	CBaseModelEntity* pProp = CreateEntityByName<CBaseModelEntity>("prop_dynamic");
	if (!pProp)
		return;

	CEntityKeyValues* pPropKeyValues = new CEntityKeyValues();
	pPropKeyValues->SetString("model", args[2]);
	pProp->DispatchSpawn(pPropKeyValues);

	Vector vecOrigin = pEnt->GetAbsOrigin();
	QAngle angRotation = pEnt->GetAbsRotation();
	pProp->Teleport(&vecOrigin, &angRotation, nullptr);

	// Purely cosmetic, same as zm_spawn_prop
	pProp->SetCollisionGroup(COLLISION_GROUP_DEBRIS);
	if (pProp->m_pCollision())
		pProp->m_pCollision->m_nSolidType = SOLID_NONE;
	pProp->CollisionRulesChanged();

	pProp->SetParent(pEnt);
	// kRenderNone alone left the stock HE grenade showing along with the bottle; a fully transparent
	// render color is what hides a model on CS2 clients (the usual "invisible player" approach)
	pEnt->m_nRenderMode = kRenderTransAlpha;
	pEnt->m_clrRender = Color(255, 255, 255, 0);

	CHandle<CBaseModelEntity> hProp = pProp->GetHandle();
	CHandle<CBaseEntity> hParent = pEnt->GetHandle();
	auto flRemaining = std::make_shared<float>(V_StringToFloat32(args[3], 10.0f));

	std::erase_if(g_vecAttachedVisuals, [](const AttachedVisual_t& attached) { return !attached.hProp.Get(); });
	g_vecAttachedVisuals.push_back({hParent, hProp});

	CTimer::Create(0.1f, TIMERFLAG_MAP | TIMERFLAG_ROUND, [hProp, hParent, flRemaining]() {
		CBaseModelEntity* pProp = hProp.Get();
		if (!pProp)
			return -1.0f;

		*flRemaining -= 0.1f;
		if (!hParent.Get() || *flRemaining <= 0.0f)
		{
			pProp->Remove();
			return -1.0f;
		}

		return 0.1f;
	});
}

// A thrown HE grenade stays around for a moment after it explodes, and the potion bottle on it with it
// (seen hovering over the blast spot) - EconomyShopPlugin removes it right at the explosion with this.
CON_COMMAND_F(zm_remove_attached_visual, "<entity_index> - Remove the models zm_attach_visual put on an entity", FCVAR_SPONLY | FCVAR_LINKED_CONCOMMAND)
{
	if (args.ArgC() < 2)
	{
		ConMsg("zm_remove_attached_visual: usage: zm_remove_attached_visual <entity_index>\n");
		return;
	}

	int iIndex = V_StringToInt32(args[1], -1);
	for (const auto& attached : g_vecAttachedVisuals)
	{
		CBaseEntity* pParent = attached.hParent.Get();
		CBaseModelEntity* pProp = attached.hProp.Get();
		if (pProp && pParent && pParent->entindex() == iIndex)
			pProp->Remove();
	}
}

// For EconomyShopPlugin's Cirno P90: the ice tracer set in weapons.vdata never showed in live
// testing, so C# draws it on every shot instead, the same way as the leader tracer (leader.cpp):
// an info_particle_system on the weapon's "muzzle_flash" attachment with control point 1 at the
// bullet's impact.
static CParticleSystem* SpawnWeaponTracer(const char* pszEffect, const Vector& vecImpact, float flLifetime, CBaseEntity* pParent,
										  const Vector* pvecStart)
{
	CParticleSystem* particle = CreateEntityByName<CParticleSystem>("info_particle_system");
	if (!particle)
		return nullptr;

	if (pParent)
	{
		particle->AcceptInput("SetParent", "!activator", pParent, nullptr);
		particle->AcceptInput("SetParentAttachment", "muzzle_flash");
	}

	// Face the shot, as the game's own tracers do: the attachment's own orientation on the world model
	// isn't the shot direction, and the tracer's local-space offsets then drew it behind the shooter too
	Vector vecFrom = pvecStart ? *pvecStart : pParent->GetAbsOrigin();
	QAngle angShot;
	VectorAngles(vecImpact - vecFrom, angShot);
	particle->Teleport(pvecStart, &angShot, nullptr);

	CEntityKeyValues* pKeyValues = new CEntityKeyValues();
	pKeyValues->SetString("effect_name", pszEffect);
	pKeyValues->SetInt("data_cp", 1);
	pKeyValues->SetVector("data_cp_value", vecImpact);
	pKeyValues->SetBool("start_active", true);

	particle->DispatchSpawn(pKeyValues);

	UTIL_AddEntityIOEvent(particle, "DestroyImmediately", nullptr, nullptr, "", flLifetime);
	UTIL_AddEntityIOEvent(particle, "Kill", nullptr, nullptr, "", flLifetime + 0.02f);
	return particle;
}

// Drawn in the world, not parented to the gun: parented to the world model's muzzle, the tracer's trail
// followed the gun and everyone saw a still beam running back through the shooter (Cirno P90,
// 2026-09-29). It now starts just in front of the shooter's eyes - where the first-person gun is - and
// runs to the impact, the same for everyone. Weapons without a player owner keep the muzzle.
CON_COMMAND_F(zm_weapon_tracer, "<weapon_index> <x> <y> <z> <effect> [lifetime] - Draw a tracer from a weapon's muzzle to a point", FCVAR_SPONLY | FCVAR_LINKED_CONCOMMAND)
{
	if (args.ArgC() < 6)
	{
		ConMsg("zm_weapon_tracer: usage: zm_weapon_tracer <weapon_index> <x> <y> <z> <effect> [lifetime]\n");
		return;
	}

	int iIndex = V_StringToInt32(args[1], -1);
	if (iIndex <= 0 || iIndex >= MAX_EDICTS)
		return;

	CBaseEntity* pWeapon = (CBaseEntity*)g_pEntitySystem->GetEntityInstance(CEntityIndex(iIndex));
	if (!pWeapon || V_strncmp(pWeapon->GetClassname(), "weapon_", 7))
		return;

	Vector vecImpact(V_StringToFloat32(args[2], 0.0f), V_StringToFloat32(args[3], 0.0f), V_StringToFloat32(args[4], 0.0f));
	float flLifetime = args.ArgC() >= 7 ? V_StringToFloat32(args[6], 0.5f) : 0.5f;

	CCSPlayerPawn* pOwner = (CCSPlayerPawn*)pWeapon->m_hOwnerEntity().Get();
	if (!pOwner || !pOwner->IsPawn())
	{
		SpawnWeaponTracer(args[5], vecImpact, flLifetime, pWeapon, nullptr);
		return;
	}

	Vector vecForward, vecRight, vecUp;
	AngleVectors(pOwner->m_angEyeAngles(), &vecForward, &vecRight, &vecUp);
	Vector vecStart = pOwner->GetEyePosition() + vecForward * 32.0f + vecRight * 5.0f - vecUp * 6.0f;
	SpawnWeaponTracer(args[5], vecImpact, flLifetime, nullptr, &vecStart);
}

// For EconomyShopPlugin's Laser Commander Pistol: one ball per shot that flies from the gun to where the
// shot ends. A single info_particle_system is moved every frame (the effect's C_OP_PositionLock keeps the
// ball on it, and clients interpolate the movement), then destroyed on arrival. The earlier way - a new
// short-lived particle spawned at each step from C# - never showed in game (2026-09-30): each copy was
// removed again within a tick.
CON_COMMAND_F(zm_projectile_particle, "<effect> <start x y z> <end x y z> <speed> [impact_effect] [impact_duration] - Fly a particle from start to end", FCVAR_SPONLY | FCVAR_LINKED_CONCOMMAND)
{
	if (args.ArgC() < 9)
	{
		ConMsg("zm_projectile_particle: usage: zm_projectile_particle <effect> <start x y z> <end x y z> <speed> [impact_effect] [impact_duration]\n");
		return;
	}

	Vector vecStart(V_StringToFloat32(args[2], 0.0f), V_StringToFloat32(args[3], 0.0f), V_StringToFloat32(args[4], 0.0f));
	Vector vecEnd(V_StringToFloat32(args[5], 0.0f), V_StringToFloat32(args[6], 0.0f), V_StringToFloat32(args[7], 0.0f));
	float flSpeed = V_StringToFloat32(args[8], 0.0f);
	Vector vecDir = vecEnd - vecStart;
	float flDistance = VectorNormalize(vecDir);
	if (flSpeed <= 0.0f || flDistance < 1.0f)
		return;

	CParticleSystem* particle = CreateEntityByName<CParticleSystem>("info_particle_system");
	if (!particle)
		return;

	QAngle angDir;
	VectorAngles(vecDir, angDir);
	particle->Teleport(&vecStart, &angDir, nullptr);

	CEntityKeyValues* pKeyValues = new CEntityKeyValues();
	pKeyValues->SetString("effect_name", args[1]);
	pKeyValues->SetBool("start_active", true);
	particle->DispatchSpawn(pKeyValues);

	CHandle<CParticleSystem> hParticle = particle->GetHandle();
	float flStartTime = GetGlobals()->curtime;
	std::string strImpact = args.ArgC() >= 10 ? args[9] : "";
	float flImpactDuration = args.ArgC() >= 11 ? V_StringToFloat32(args[10], 1.0f) : 1.0f;

	// Not TIMERFLAG_ROUND: the timer has to outlive a round restart to remove a ball still in flight
	CTimer::Create(0.0f, TIMERFLAG_MAP, [hParticle, vecStart, vecEnd, vecDir, flDistance, flSpeed, flStartTime, strImpact, flImpactDuration]() {
		CParticleSystem* pParticle = hParticle.Get();
		if (!pParticle)
			return -1.0f;

		float flTravelled = (GetGlobals()->curtime - flStartTime) * flSpeed;
		if (flTravelled < flDistance)
		{
			Vector vecPos = vecStart + vecDir * flTravelled;
			pParticle->Teleport(&vecPos, nullptr, nullptr);
			return 0.0f;
		}

		// Gone the moment it arrives, not left to fade out at the impact
		pParticle->AcceptInput("DestroyImmediately");
		UTIL_AddEntityIOEvent(pParticle, "Kill", nullptr, nullptr, "", 0.02f);

		if (!strImpact.empty())
		{
			CParticleSystem* pImpact = CreateEntityByName<CParticleSystem>("info_particle_system");
			if (pImpact)
			{
				pImpact->Teleport(&vecEnd, nullptr, nullptr);
				CEntityKeyValues* pImpactKeyValues = new CEntityKeyValues();
				pImpactKeyValues->SetString("effect_name", strImpact.c_str());
				pImpactKeyValues->SetBool("start_active", true);
				pImpact->DispatchSpawn(pImpactKeyValues);
				UTIL_AddEntityIOEvent(pImpact, "Kill", nullptr, nullptr, "", flImpactDuration);
			}
		}

		return -1.0f;
	});
}

// For EconomyShopPlugin's custom weapons that carry their own effect while held (Dark Souls
// sword's blade flame), re-sent by C# about every second since the effect stops itself.
// A short-lived info_particle_system parented to the weapon's attachment, the same way the leader
// tracer is attached to "muzzle_flash" (leader.cpp). DispatchParticleEffect was tried first and
// doesn't work for this: it ignores the attachment name (the flame sat at the weapon's origin
// beside the player, or at the feet when sent on the pawn), and as a temp effect it only reached
// players standing right next to the owner.
//
// The owner gets separate copies placed along the first-person blade: in the owner's own view the
// flame (a viewmodel effect) otherwise lands bottom right of the screen. They're positioned in the
// owner's *view* frame (tunable live with these cvars, defaults estimated from a screenshot of the
// Dark Souls sword), then parented to the weapon attachment with SetParentAttachmentMaintainOffset
// (the flashlight's Teleport/SetParent sequence). They must stay parented directly to the weapon -
// routed through an anchor entity the owner's flame wasn't drawn at all - and the
// SetLocalOrigin/SetLocalAngles inputs do nothing. Since they follow the third-person hand, not the
// first-person model (the server has no first-person entity in CS2), they only line up with the
// blade while the owner holds still: HeldParticleOwnerThink shows them only then and removes them
// the moment the owner moves, presses any key, turns the mouse or attacks (the user's call: the
// flame only burns while standing still). Each side's copies are hidden from the other in CheckTransmit.
CConVar<CUtlString> g_cvarZMHeldParticleOwnerOffset("zm_held_particle_owner_offset", FCVAR_NONE, "\"forward left up\" position of a held weapon's particle in its owner's view, from the eyes", "18 -1.2 -2.7");
CConVar<CUtlString> g_cvarZMHeldParticleOwnerAngles("zm_held_particle_owner_angles", FCVAR_NONE, "\"pitch yaw roll\" of a held weapon's particle in its owner's view (the effect points along its up axis: +pitch tilts it forward, -roll tilts it left)", "54 0 -57");
CConVar<int> g_cvarZMHeldParticleOwnerSegments("zm_held_particle_owner_segments", FCVAR_NONE, "How many copies of a held weapon's particle are chained along the blade in its owner's view", 2, true, 1, true, 5);
CConVar<float> g_cvarZMHeldParticleOwnerSpacing("zm_held_particle_owner_spacing", FCVAR_NONE, "Distance between chained copies of a held weapon's particle in its owner's view", 18.0f, true, 1.0f, true, 100.0f);
CConVar<float> g_cvarZMHeldParticleOwnerStillTime("zm_held_particle_owner_still_time", FCVAR_NONE, "How long the owner must hold still before their own copy of a held weapon's particle shows", 0.3f, true, 0.0f, true, 10.0f);
CConVar<bool> g_cvarZMHeldParticleOwnerHideOnMove("zm_held_particle_owner_hide_on_move", FCVAR_NONE, "Also hide the owner's own copy of a held weapon's particle while they move or press any key (it's always hidden while turning the mouse or attacking)", true);

struct HeldParticle_t
{
	CHandle<CParticleSystem> hParticle;
	int iOwnerSlot;
	bool bOwnerCopy;
};
std::vector<HeldParticle_t> g_vecHeldParticles;

// The owner's side, per player slot: what C# last asked to show, and whether they're standing still
struct HeldParticleOwnerState_t
{
	CHandle<CBaseEntity> hWeapon;
	std::string strEffect;
	std::string strAttachment;
	float flLastRequest = -1.0f;
	QAngle angLastEye;
	float flStillSince = 0.0f;
	float flLastSpawn = -100.0f;
};
HeldParticleOwnerState_t g_HeldParticleOwnerState[MAXPLAYERS];
std::weak_ptr<CTimer> g_pHeldParticleOwnerTimer;

// World particles only one player sees (zm_owner_particle), kept apart from the held-weapon list so
// the sword flame's cleanup (RemoveOwnerHeldParticles) never touches them
std::vector<HeldParticle_t> g_vecOwnerOnlyParticles;

void ZM_FilterHeldParticleTransmit(int iPlayerSlot, CBitVec<MAX_EDICTS>* pTransmitEntity)
{
	for (const auto& held : g_vecHeldParticles)
	{
		CParticleSystem* pParticle = held.hParticle.Get();
		if (pParticle && (held.iOwnerSlot == iPlayerSlot) != held.bOwnerCopy)
			pTransmitEntity->Clear(pParticle->entindex());
	}

	for (const auto& owned : g_vecOwnerOnlyParticles)
	{
		CParticleSystem* pParticle = owned.hParticle.Get();
		if (pParticle && owned.iOwnerSlot != iPlayerSlot)
			pTransmitEntity->Clear(pParticle->entindex());
	}
}

// For EconomyShopPlugin's hit markers: a screen-space particle (drawn at the crosshair, from the N4A
// pack) plus a sound, both for one player only. Sent the way the round-win overlays are
// (DispatchParticle with PATTACH_MAIN_VIEW, a screen-space effect too) and the chat "tick" is
// (EmitSoundFilter with a CSingleRecipientFilter). An info_particle_system at the player's eyes
// showed nothing: a screen-space effect reads its control point as a screen position.
CON_COMMAND_F(zm_hitmarker, "<player_slot> <effect> [sound] - Show a screen-space particle (and play a sound) to one player only", FCVAR_SPONLY | FCVAR_LINKED_CONCOMMAND)
{
	if (args.ArgC() < 3)
	{
		ConMsg("zm_hitmarker: usage: zm_hitmarker <player_slot> <effect> [sound]\n");
		return;
	}

	int iSlot = V_StringToInt32(args[1], -1);
	CCSPlayerController* pController = iSlot >= 0 && iSlot < MAXPLAYERS ? CCSPlayerController::FromSlot(iSlot) : nullptr;
	CCSPlayerPawn* pPawn = pController ? pController->GetPlayerPawn() : nullptr;
	if (!pPawn)
	{
		ConMsg("zm_hitmarker: no pawn for slot %d\n", iSlot);
		return;
	}

	CSingleRecipientFilter filter(iSlot);
	pPawn->DispatchParticle(args[2], &filter, PATTACH_MAIN_VIEW);

	if (args.ArgC() >= 4 && args[3][0])
		pController->EmitSoundFilter(filter, args[3]);
}

// For EconomyShopPlugin's damage numbers (HanZombiePlague's Fortnite digits, one particle per digit):
// an ordinary world particle at a position, like zm_spawn_particle, but hidden from everyone except
// one player in CheckTransmit - the same way HanHitMarkS2 limits its digits to the attacker.
CON_COMMAND_F(zm_owner_particle, "<player_slot> <effect> <x> <y> <z> [lifetime] - Play a particle at a position that only one player sees", FCVAR_SPONLY | FCVAR_LINKED_CONCOMMAND)
{
	if (args.ArgC() < 6)
	{
		ConMsg("zm_owner_particle: usage: zm_owner_particle <player_slot> <effect> <x> <y> <z> [lifetime]\n");
		return;
	}

	int iSlot = V_StringToInt32(args[1], -1);
	if (iSlot < 0 || iSlot >= MAXPLAYERS || !CCSPlayerController::FromSlot(iSlot))
		return;

	std::erase_if(g_vecOwnerOnlyParticles, [](const HeldParticle_t& owned) { return !owned.hParticle.Get(); });

	Vector origin(V_StringToFloat32(args[3], 0.0f), V_StringToFloat32(args[4], 0.0f), V_StringToFloat32(args[5], 0.0f));

	CParticleSystem* particle = CreateEntityByName<CParticleSystem>("info_particle_system");
	if (!particle)
		return;

	particle->m_bStartActive(true);
	particle->m_iszEffectName(args[2]);
	particle->Teleport(&origin, nullptr, nullptr);
	particle->DispatchSpawn();

	// Hidden from the others from the first CheckTransmit on - this frame's snapshot is taken after the command
	g_vecOwnerOnlyParticles.push_back({particle->GetHandle(), iSlot, true});

	float flLifetime = args.ArgC() >= 7 ? V_StringToFloat32(args[6], 1.0f) : 1.0f;
	CHandle<CParticleSystem> hParticle = particle->GetHandle();

	CTimer::Create(flLifetime, TIMERFLAG_MAP | TIMERFLAG_ROUND, [hParticle]() {
		CParticleSystem* pParticle = hParticle.Get();
		if (pParticle)
			pParticle->Remove();

		return -1.0f;
	});
}

// For EconomyShopPlugin's snow (2026-11-26): an info_particle_system the plugin created itself (parented to a player's pawn)
// is hidden from everyone except that player from now on, through the same list as zm_owner_particle. Otherwise everyone
// would also see the snow of every other player standing near them.
CON_COMMAND_F(zm_owner_only, "<entity_index> <player_slot> - Hide an info_particle_system from everyone except one player", FCVAR_SPONLY | FCVAR_LINKED_CONCOMMAND)
{
	if (args.ArgC() < 3)
	{
		ConMsg("zm_owner_only: usage: zm_owner_only <entity_index> <player_slot>\n");
		return;
	}

	int iIndex = V_StringToInt32(args[1], -1);
	int iSlot = V_StringToInt32(args[2], -1);
	if (iIndex <= 0 || iIndex >= MAX_EDICTS || iSlot < 0 || iSlot >= MAXPLAYERS)
		return;

	CBaseEntity* pEnt = (CBaseEntity*)g_pEntitySystem->GetEntityInstance(CEntityIndex(iIndex));
	if (!pEnt || V_strcmp(pEnt->GetClassname(), "info_particle_system"))
		return;

	std::erase_if(g_vecOwnerOnlyParticles, [](const HeldParticle_t& owned) { return !owned.hParticle.Get(); });
	g_vecOwnerOnlyParticles.push_back({((CParticleSystem*)pEnt)->GetHandle(), iSlot, true});
}

static void KillHeldParticleLater(CParticleSystem* pParticle)
{
	// Outlives the ~1s re-send interval a little so consecutive flames overlap instead of flickering.
	UTIL_AddEntityIOEvent(pParticle, "DestroyImmediately", nullptr, nullptr, "", 1.4f);
	UTIL_AddEntityIOEvent(pParticle, "Kill", nullptr, nullptr, "", 1.45f);
}

static CParticleSystem* SpawnHeldParticle(CBaseEntity* pWeapon, const char* pszEffect, const char* pszAttachment)
{
	CParticleSystem* particle = CreateEntityByName<CParticleSystem>("info_particle_system");
	if (!particle)
		return nullptr;

	particle->AcceptInput("SetParent", "!activator", pWeapon, nullptr);
	particle->AcceptInput("SetParentAttachment", pszAttachment);
	particle->m_bStartActive(true);
	particle->m_iszEffectName(pszEffect);
	particle->DispatchSpawn();
	KillHeldParticleLater(particle);
	return particle;
}

static void SpawnOwnerHeldParticles(CBaseEntity* pWeapon, CCSPlayerPawn* pOwner, int iOwnerSlot, const char* pszEffect, const char* pszAttachment)
{
	Vector vecOffset;
	QAngle angOffset;
	sscanf(g_cvarZMHeldParticleOwnerOffset.Get().String(), "%f %f %f", &vecOffset.x, &vecOffset.y, &vecOffset.z);
	sscanf(g_cvarZMHeldParticleOwnerAngles.Get().String(), "%f %f %f", &angOffset.x, &angOffset.y, &angOffset.z);

	// View frame: x forward, y left, z up
	Vector vecForward, vecRight, vecUp;
	AngleVectors(pOwner->m_angEyeAngles(), &vecForward, &vecRight, &vecUp);
	auto ToWorld = [&](const Vector& v) { return vecForward * v.x - vecRight * v.y + vecUp * v.z; };

	Vector vecOffsetForward, vecOffsetRight, vecOffsetUp;
	AngleVectors(angOffset, &vecOffsetForward, &vecOffsetRight, &vecOffsetUp);
	Vector vecAxis = ToWorld(vecOffsetUp);

	QAngle angles;
	VectorAngles(ToWorld(vecOffsetForward), vecAxis, angles);

	Vector vecStart = pOwner->GetEyePosition() + ToWorld(vecOffset);
	for (int i = 0; i < g_cvarZMHeldParticleOwnerSegments.Get(); i++)
	{
		CParticleSystem* particle = CreateEntityByName<CParticleSystem>("info_particle_system");
		if (!particle)
			return;

		particle->m_bStartActive(true);
		particle->m_iszEffectName(pszEffect);
		particle->DispatchSpawn();

		Vector vecOrigin = vecStart + vecAxis * (g_cvarZMHeldParticleOwnerSpacing.Get() * i);
		particle->Teleport(&vecOrigin, &angles, nullptr);
		particle->SetParent(pWeapon);
		particle->AcceptInput("SetParentAttachmentMaintainOffset", pszAttachment);

		KillHeldParticleLater(particle);
		g_vecHeldParticles.push_back({particle->GetHandle(), iOwnerSlot, true});
	}
}

static void RemoveOwnerHeldParticles(int iOwnerSlot)
{
	for (const auto& held : g_vecHeldParticles)
	{
		CParticleSystem* pParticle = held.hParticle.Get();
		if (pParticle && held.bOwnerCopy && held.iOwnerSlot == iOwnerSlot)
		{
			pParticle->AcceptInput("DestroyImmediately");
			pParticle->Remove();
		}
	}
}

static float HeldParticleOwnerThink()
{
	const float flNow = GetGlobals()->curtime;
	bool bAnyActive = false;

	for (int i = 0; i < MAXPLAYERS; i++)
	{
		HeldParticleOwnerState_t& state = g_HeldParticleOwnerState[i];
		if (state.flLastRequest < 0.0f)
			continue;

		CBaseEntity* pWeapon = state.hWeapon.Get();
		CCSPlayerController* pController = CCSPlayerController::FromSlot(i);
		CCSPlayerPawn* pPawn = pController ? pController->GetPlayerPawn() : nullptr;

		// C# re-sends about every second while the weapon is out; a stale request means it's gone
		if (!pWeapon || !pPawn || !pPawn->IsAlive() || flNow - state.flLastRequest > 1.5f || flNow < state.flLastRequest)
		{
			RemoveOwnerHeldParticles(i);
			state.flLastRequest = -1.0f;
			continue;
		}
		bAnyActive = true;

		const QAngle angEye = pPawn->m_angEyeAngles();
		const bool bLooked = angEye != state.angLastEye;
		state.angLastEye = angEye;

		const uint64 nButtons = pPawn->m_pMovementServices() ? pPawn->m_pMovementServices()->m_nButtons().m_pButtonStates()[0] : 0;
		const bool bMoving = pPawn->m_vecAbsVelocity().Length() > 1.0f;

		// Turning the mouse and swinging always hide it; moving and other keys unless the cvar is off
		const bool bHide = bLooked || (nButtons & (IN_ATTACK | IN_ATTACK2)) ||
						   (g_cvarZMHeldParticleOwnerHideOnMove.Get() && (nButtons || bMoving));

		if (bHide)
		{
			RemoveOwnerHeldParticles(i);
			state.flStillSince = flNow;
			state.flLastSpawn = -100.0f;
			continue;
		}

		if (flNow - state.flStillSince >= g_cvarZMHeldParticleOwnerStillTime.Get() && flNow - state.flLastSpawn >= 0.9f)
		{
			SpawnOwnerHeldParticles(pWeapon, pPawn, i, state.strEffect.c_str(), state.strAttachment.c_str());
			state.flLastSpawn = flNow;
		}
	}

	return bAnyActive ? 0.05f : -1.0f;
}

CON_COMMAND_F(zm_dispatch_particle, "<entity_index> <effect_name> <attachment_name> - Show a particle on an entity attachment for a moment", FCVAR_SPONLY | FCVAR_LINKED_CONCOMMAND)
{
	if (args.ArgC() < 4)
	{
		ConMsg("zm_dispatch_particle: usage: zm_dispatch_particle <entity_index> <effect_name> <attachment_name>\n");
		return;
	}

	int iIndex = V_StringToInt32(args[1], -1);
	if (iIndex <= 0 || iIndex >= MAX_EDICTS)
		return;

	// Only ever meant for a held weapon; the queued command can run after a map change or weapon
	// removal, when the index may point at nothing or at an unrelated entity.
	CBaseEntity* pEnt = (CBaseEntity*)g_pEntitySystem->GetEntityInstance(CEntityIndex(iIndex));
	if (!pEnt || V_strncmp(pEnt->GetClassname(), "weapon_", 7))
		return;

	CCSPlayerPawn* pOwner = (CCSPlayerPawn*)pEnt->m_hOwnerEntity().Get();
	CCSPlayerController* pOwnerController = pOwner && pOwner->IsPawn() ? pOwner->GetOriginalController() : nullptr;

	std::erase_if(g_vecHeldParticles, [](const HeldParticle_t& held) { return !held.hParticle.Get(); });

	CParticleSystem* pOthers = SpawnHeldParticle(pEnt, args[2], args[3]);
	if (!pOwnerController)
		return;

	const int iSlot = pOwnerController->GetPlayerSlot();
	if (pOthers)
		g_vecHeldParticles.push_back({pOthers->GetHandle(), iSlot, false});

	// The owner's own copies are shown by HeldParticleOwnerThink, only while they stand still
	HeldParticleOwnerState_t& state = g_HeldParticleOwnerState[iSlot];
	if (state.hWeapon.Get() != pEnt || state.flLastRequest < 0.0f)
	{
		state.flStillSince = GetGlobals()->curtime;
		state.flLastSpawn = -100.0f;
		state.angLastEye = pOwner->m_angEyeAngles();
	}
	state.hWeapon = pEnt->GetHandle();
	state.strEffect = args[2];
	state.strAttachment = args[3];
	state.flLastRequest = GetGlobals()->curtime;

	if (g_pHeldParticleOwnerTimer.expired())
		g_pHeldParticleOwnerTimer = CTimer::Create(0.0f, TIMERFLAG_MAP, HeldParticleOwnerThink);
}

// For EconomyShopPlugin's custom weapons that shouldn't be inspected (the Dark Souls sword: its
// first-person flame can't follow the inspect animation). IN_LOOK_AT_WEAPON is stripped from the
// owner's usercmds in Detour_ProcessUsercmds while one of these weapons is their active weapon.
std::vector<CHandle<CBaseEntity>> g_vecNoInspectWeapons;

bool ZM_IsInspectBlocked(CCSPlayerController* pController)
{
	if (g_vecNoInspectWeapons.empty())
		return false;

	CCSPlayerPawn* pPawn = pController->GetPlayerPawn();
	if (!pPawn || !pPawn->IsAlive() || !pPawn->m_pWeaponServices())
		return false;

	CBasePlayerWeapon* pActive = pPawn->m_pWeaponServices()->m_hActiveWeapon().Get();
	if (!pActive)
		return false;

	for (const auto& hWeapon : g_vecNoInspectWeapons)
		if (hWeapon.Get() == pActive)
			return true;

	return false;
}

CON_COMMAND_F(zm_block_inspect, "<weapon_index> - Block weapon inspect while this weapon is held", FCVAR_SPONLY | FCVAR_LINKED_CONCOMMAND)
{
	if (args.ArgC() < 2)
	{
		ConMsg("zm_block_inspect: usage: zm_block_inspect <weapon_index>\n");
		return;
	}

	int iIndex = V_StringToInt32(args[1], -1);
	if (iIndex <= 0 || iIndex >= MAX_EDICTS)
		return;

	CBaseEntity* pEnt = (CBaseEntity*)g_pEntitySystem->GetEntityInstance(CEntityIndex(iIndex));
	if (!pEnt || V_strncmp(pEnt->GetClassname(), "weapon_", 7))
		return;

	std::erase_if(g_vecNoInspectWeapons, [](const CHandle<CBaseEntity>& hWeapon) { return !hWeapon.Get(); });
	g_vecNoInspectWeapons.push_back(pEnt->GetHandle());
}

// For EconomyShopPlugin's custom weapons. A client builds a weapon's first-person model the first
// time that weapon is drawn and ignores later model changes, and GiveNamedItem can draw the new
// weapon immediately (auto-switch to a better weapon), so the model has to be set in the same call
// that creates it, before any snapshot reaches a client. A knife the player already carries is
// removed first, since a player can only hold one.
CON_COMMAND_F(zm_give_custom_weapon, "<userid> <classname> <model_path> [vdata_subclass|-] [custom_name] - Give a player a weapon with a custom model", FCVAR_SPONLY | FCVAR_LINKED_CONCOMMAND)
{
	if (args.ArgC() < 4)
	{
		ConMsg("zm_give_custom_weapon: usage: zm_give_custom_weapon <userid> <classname> <model_path>\n");
		return;
	}

	CCSPlayerController* pTarget = CCSPlayerController::FromSlot(g_playerManager->GetSlotFromUserId(V_StringToUint16(args[1], 0)).Get());
	CCSPlayerPawn* pPawn = pTarget ? pTarget->GetPlayerPawn() : nullptr;
	if (!pPawn || !pPawn->m_pWeaponServices() || !pPawn->m_pItemServices())
	{
		ConMsg("zm_give_custom_weapon: no pawn for userid %s\n", args[1]);
		return;
	}

	// The weapon already in the new one's slot is taken away first - a player holds one knife and one
	// primary, and GiveNamedItem with the slot taken dropped the new gun on the floor in front of them
	// (X9 Perlica bought while holding an AK-47, 2026-09-29).
	const WeaponInfo_t* pInfo = FindWeaponInfoByClass(args[2]);
	const bool bKnife = !V_strncmp(args[2], "weapon_knife", 12);
	if (bKnife || (pInfo && (pInfo->m_eSlot == GEAR_SLOT_RIFLE || pInfo->m_eSlot == GEAR_SLOT_PISTOL)))
	{
		const gear_slot_t eSlot = bKnife ? GEAR_SLOT_KNIFE : pInfo->m_eSlot;
		CUtlVector<CHandle<CBasePlayerWeapon>>* weapons = pPawn->m_pWeaponServices()->m_hMyWeapons();
		FOR_EACH_VEC(*weapons, i)
		{
			CBasePlayerWeapon* pWeapon = (*weapons)[i].Get();
			if (pWeapon && pWeapon->GetWeaponVData()->m_GearSlot() == eSlot)
			{
				// Drop first so the slot is free right now - Remove() alone only deletes at frame end
				pPawn->m_pWeaponServices()->DropWeapon(pWeapon);
				pWeapon->Remove();
				break;
			}
		}
	}

	// Every knife type is a weapon_knife entity told apart by its item definition index, so
	// GiveNamedItem("weapon_knife_karambit") gives nothing - give a plain knife and switch its
	// subclass instead (same as knife skin plugins do). Falls back to the plain knife on failure
	// so the player is never left without one after their old knife was removed above.
	bool bKnifeSubclass = pInfo && pInfo->m_eSlot == GEAR_SLOT_KNIFE && V_strcmp(args[2], "weapon_knife");

	g_bZMGivingCustomWeapon = true;
	CBasePlayerWeapon* pWeapon = pPawn->m_pItemServices()->GiveNamedItem(bKnifeSubclass ? "weapon_knife" : args[2]);
	g_bZMGivingCustomWeapon = false;
	if (!pWeapon)
		return;

	if (bKnifeSubclass)
	{
		char szDefIndex[8];
		V_snprintf(szDefIndex, sizeof(szDefIndex), "%d", pInfo->m_iItemDefinitionIndex);
		pWeapon->AcceptInput("ChangeSubclass", szDefIndex);
		pWeapon->m_AttributeManager().m_Item().m_iItemDefinitionIndex = pInfo->m_iItemDefinitionIndex;
	}

	// For "weapon_knife" the game hands out the player's own knife from their inventory (a Butterfly with its skin, say).
	// Without this our model went onto that knife's type, so it was held and animated wrong and could show their skin
	// (2026-12-28, user: "players with their own knife"). Its type, item ID and skin attributes are taken off here,
	// before any snapshot reaches a client.
	if (bKnife && pInfo)
	{
		CEconItemView& item = pWeapon->m_AttributeManager().m_Item();
		if (item.m_iItemDefinitionIndex() != pInfo->m_iItemDefinitionIndex)
		{
			ConMsg("zm_give_custom_weapon: userid %s has their own knife (%d), changed to %d\n", args[1], item.m_iItemDefinitionIndex(), pInfo->m_iItemDefinitionIndex);
			char szDefIndex[8];
			V_snprintf(szDefIndex, sizeof(szDefIndex), "%d", pInfo->m_iItemDefinitionIndex);
			pWeapon->AcceptInput("ChangeSubclass", szDefIndex);
			item.m_iItemDefinitionIndex = pInfo->m_iItemDefinitionIndex;
		}
		item.m_iItemID = 0;
		item.m_iItemIDLow = 0;
		item.m_iItemIDHigh = 0;
		item.m_AttributeList().m_Attributes()->RemoveAll();
		item.m_NetworkedDynamicAttributes().m_Attributes()->RemoveAll();
	}

	// Optional 5th arg: a weapons.vdata class of its own that frostg adds on top of <classname>
	// (e.g. weapon_knife_flower on weapon_knife) - these have no item definition index, so the
	// subclass is switched by name. Logged either way while it's new: whether the input takes a name
	// (and not only an item definition index) is what the first live test has to show.
	if (args.ArgC() >= 5 && V_strcmp(args[4], "-"))
	{
		CEntitySubclassVDataBase* pVDataBefore = pWeapon->GetVData();
		pWeapon->AcceptInput("ChangeSubclass", args[4]);
		CEntitySubclassVDataBase* pVDataAfter = pWeapon->GetVData();
		ConMsg("zm_give_custom_weapon: subclass %s on %s %s (vdata %p -> %p, clip %d)\n", args[4], args[2],
			   pVDataAfter != pVDataBefore ? "APPLIED" : "NOT applied", pVDataBefore, pVDataAfter, pWeapon->m_iClip1());
	}

	// Optional 6th arg: the shop's name for it, as the item's custom name (a name tag), set in the same call
	// as the model so it's there before the first snapshot. The client only reads a custom name from an item
	// with an item ID; the fake one is what skin plugins (WeaponPaints) use.
	if (args.ArgC() >= 6 && args[5][0])
	{
		CEconItemView& item = pWeapon->m_AttributeManager().m_Item();
		item.m_iItemID = 16384;
		item.m_iItemIDLow = 16384;
		item.m_iItemIDHigh = 16384;
		item.m_iAccountID = (uint32_t)(pTarget->m_steamID() & 0xFFFFFFFF);
		V_strncpy(item.m_szCustomName(), args[5], 161);
	}

	pWeapon->SetModel(args[3]);
}

// For EconomyShopPlugin's Pulse Rifle orb, which has no real entity to call EmitSound on (it's a
// plugin-side simulated projectile, not a spawned game entity) - spawns an invisible info_target
// at the position just to anchor a positioned EmitSound call, same short-lived CHandle+CTimer
// cleanup pattern as zm_spawn_particle above.
CON_COMMAND_F(zm_play_sound_at, "<x> <y> <z> <sound_event> [cleanup_delay] - Play a sound event at a position", FCVAR_SPONLY | FCVAR_LINKED_CONCOMMAND)
{
	if (args.ArgC() < 5)
		return;

	Vector origin(V_StringToFloat32(args[1], 0.0f), V_StringToFloat32(args[2], 0.0f), V_StringToFloat32(args[3], 0.0f));

	CBaseEntity* pAnchor = CreateEntityByName<CBaseEntity>("info_target");
	if (!pAnchor)
		return;

	pAnchor->Teleport(&origin, nullptr, nullptr);
	pAnchor->DispatchSpawn();
	pAnchor->EmitSound(args[4]);

	float flCleanupDelay = args.ArgC() > 5 ? V_StringToFloat32(args[5], 3.0f) : 3.0f;
	CHandle<CBaseEntity> hAnchor = pAnchor->GetHandle();

	CTimer::Create(flCleanupDelay, TIMERFLAG_MAP | TIMERFLAG_ROUND, [hAnchor]() {
		CBaseEntity* pAnchor = hAnchor.Get();
		if (pAnchor)
			pAnchor->Remove();

		return -1.0f;
	});
}

// Same purpose as zm_spawn_particle above, but for a visible model instead of a particle effect -
// used by EconomyShopPlugin's Rocket Launcher to show the actual rpg_rocket.vmdl traveling along
// the shot's path (spawned repeatedly along each step, same short-lived CHandle+CTimer cleanup
// pattern as above, and the same CEntityKeyValues model-spawn approach already proven for the
// freeze grenade's ice cube prop_dynamic further down in this file).
CON_COMMAND_F(zm_spawn_prop, "<x> <y> <z> <pitch> <yaw> <roll> <model_path> <duration> - Spawn a temporary model prop at a position", FCVAR_SPONLY | FCVAR_LINKED_CONCOMMAND)
{
	if (args.ArgC() < 9)
		return;

	Vector origin(V_StringToFloat32(args[1], 0.0f), V_StringToFloat32(args[2], 0.0f), V_StringToFloat32(args[3], 0.0f));
	QAngle angles(V_StringToFloat32(args[4], 0.0f), V_StringToFloat32(args[5], 0.0f), V_StringToFloat32(args[6], 0.0f));

	CBaseModelEntity* pProp = CreateEntityByName<CBaseModelEntity>("prop_dynamic");
	if (!pProp)
		return;

	CEntityKeyValues* pPropKeyValues = new CEntityKeyValues();
	pPropKeyValues->SetString("model", args[7]);
	pProp->DispatchSpawn(pPropKeyValues);
	pProp->Teleport(&origin, &angles, nullptr);

	// Keeps this non-solid for entity-vs-entity collision response (players/other entities won't
	// bump into or stand on a purely cosmetic prop like the parachute canopy or ice cube effect).
	//
	// NOTE: this does NOT stop a mask-based trace (e.g. EconomyShopPlugin's
	// Trace.TraceEndShape(..., Masks.SolidBrushOnly), used for the Rocket Launcher's wall
	// detection) from reporting a hit on this entity. Confirmed by diagnostic readback that
	// m_nSolidType really is SOLID_NONE (0) on this entity afterwards, yet a trace run the very
	// next tick still hit it anyway - whatever physics/broadphase representation that trace type
	// actually queries isn't driven by this schema field (nor by m_collisionAttribute.m_nInteractsAs,
	// tried earlier - same result). So a fast-moving per-tick trace projectile must NOT spawn one
	// of these along its own flight path (it will keep self-colliding with its own previous tick's
	// prop) - EconomyShopPlugin's rocket now uses a particle-only trail instead, like the pulse orb.
	pProp->SetCollisionGroup(COLLISION_GROUP_DEBRIS);
	if (pProp->m_pCollision())
		pProp->m_pCollision->m_nSolidType = SOLID_NONE;
	pProp->CollisionRulesChanged();

	float flDuration = V_StringToFloat32(args[8], 2.0f);
	CHandle<CBaseModelEntity> hProp = pProp->GetHandle();

	CTimer::Create(flDuration, TIMERFLAG_MAP | TIMERFLAG_ROUND, [hProp]() {
		CBaseModelEntity* pProp = hProp.Get();
		if (pProp)
			pProp->Remove();

		return -1.0f;
	});
}

// Repositions an entity already spawned by zm_spawn_prop instead of spawning a new one - lets
// EconomyShopPlugin's Rocket Launcher move ONE persistent trail model each tick instead of
// creating/destroying a fresh prop every 0.03s. A brand new entity each tick has no interpolation
// history on the client, so it visually pops from position to position; a single entity moved via
// Teleport gets the same client-side interpolation as any other networked entity, giving smooth
// motion between server ticks.
CON_COMMAND_F(zm_move_prop, "<entity_index> <x> <y> <z> <pitch> <yaw> <roll> - Teleport an existing prop", FCVAR_SPONLY | FCVAR_LINKED_CONCOMMAND)
{
	if (args.ArgC() < 8)
	{
		ConMsg("zm_move_prop: usage: zm_move_prop <entity_index> <x> <y> <z> <pitch> <yaw> <roll>\n");
		return;
	}

	int iIndex = V_StringToInt32(args[1], -1);
	if (iIndex < 0)
	{
		ConMsg("zm_move_prop: invalid entity_index '%s'\n", args[1]);
		return;
	}

	CBaseEntity* pRawEnt = (CBaseEntity*)g_pEntitySystem->GetEntityInstance(CEntityIndex(iIndex));
	if (!pRawEnt)
		return;

	Vector origin(V_StringToFloat32(args[2], 0.0f), V_StringToFloat32(args[3], 0.0f), V_StringToFloat32(args[4], 0.0f));
	QAngle angles(V_StringToFloat32(args[5], 0.0f), V_StringToFloat32(args[6], 0.0f), V_StringToFloat32(args[7], 0.0f));

	pRawEnt->Teleport(&origin, &angles, nullptr);
}

// Parents an already-spawned prop (from zm_spawn_prop) to a player's pawn at a named attachment
// or bone, so it rides along fully animated (walking, jumping, looking around) via the engine's
// own bone-merge system - no per-tick repositioning needed at all, unlike zm_move_prop. Built for
// EconomyShopPlugin's Jetpack model (rigged with a single "spine_3" bone, meant to be worn on a
// player's back). Uses the exact same AcceptInput("SetParent"/"SetParentAttachment", ...) pattern
// already proven in leader.cpp (parenting a particle to a weapon's "muzzle_flash" attachment).
CON_COMMAND_F(zm_attach_prop, "<entity_index> <userid> <attachment_name> - Parent an existing prop to a player", FCVAR_SPONLY | FCVAR_LINKED_CONCOMMAND)
{
	if (args.ArgC() < 4)
	{
		ConMsg("zm_attach_prop: usage: zm_attach_prop <entity_index> <userid> <attachment_name>\n");
		return;
	}

	int iIndex = V_StringToInt32(args[1], -1);
	if (iIndex < 0)
		return;

	CBaseEntity* pProp = (CBaseEntity*)g_pEntitySystem->GetEntityInstance(CEntityIndex(iIndex));
	if (!pProp)
	{
		ConMsg("zm_attach_prop: no entity at index %d\n", iIndex);
		return;
	}

	CCSPlayerController* pTarget = CCSPlayerController::FromSlot(g_playerManager->GetSlotFromUserId(V_StringToUint16(args[2], 0)).Get());
	CCSPlayerPawn* pPawn = pTarget ? pTarget->GetPlayerPawn() : nullptr;
	if (!pPawn)
	{
		ConMsg("zm_attach_prop: no pawn for userid %s\n", args[2]);
		return;
	}

	pProp->SetParent(pPawn);
	pProp->AcceptInput("SetParentAttachment", args[3]);
}

// Explicitly removes an entity by index - used to make the Rocket Launcher's persistent trail
// prop (see zm_move_prop above) disappear immediately on detonation, instead of waiting out its
// original zm_spawn_prop duration and lingering visibly through/after the explosion.
CON_COMMAND_F(zm_remove_entity, "<entity_index> - Remove an entity", FCVAR_SPONLY | FCVAR_LINKED_CONCOMMAND)
{
	if (args.ArgC() < 2)
	{
		ConMsg("zm_remove_entity: missing <entity_index> argument\n");
		return;
	}

	int iIndex = V_StringToInt32(args[1], -1);
	if (iIndex < 0)
		return;

	CBaseEntity* pRawEnt = (CBaseEntity*)g_pEntitySystem->GetEntityInstance(CEntityIndex(iIndex));
	if (pRawEnt)
		pRawEnt->Remove();
}

// Fires a bare Source1LegacyGameEvent (no payload needed) to one specific client - built for
// EconomyShopPlugin's Exojump/Jetpack HUD icons. The ZMBIO ASSETS addon (already mounted on this
// server) ships its own Panorama HUD panels for exactly these (panorama/layout/zmbio_hud.xml +
// zmbio_hud.js, confirmed by decompiling that addon) that GameEvents.Subscribe to
// "zmbio_exojump_show"/"_hide" and "zmbio_jetpack_show"/"_hide" and toggle a corner icon's
// visibility - so no Workshop republish is needed, just firing the event this already-mounted
// addon is listening for. Modeled on CreateHudMessage (hud_manager.cpp) and ZM_InfectShake's
// CSingleRecipientFilter usage, both already proven in this codebase.
CON_COMMAND_F(zm_fire_client_event, "<userid> <event_name> - Fire a bare game event to one client", FCVAR_SPONLY | FCVAR_LINKED_CONCOMMAND)
{
	if (args.ArgC() < 3)
	{
		ConMsg("zm_fire_client_event: usage: zm_fire_client_event <userid> <event_name>\n");
		return;
	}

	CCSPlayerController* pTarget = CCSPlayerController::FromSlot(g_playerManager->GetSlotFromUserId(V_StringToUint16(args[1], 0)).Get());
	if (!pTarget)
	{
		ConMsg("zm_fire_client_event: no player for userid %s\n", args[1]);
		return;
	}

	// bForce=true is required here: CreateEvent() returns NULL not just for an unknown event name
	// but also whenever nobody has called AddListener for it - which is always true for these events,
	// since their only "listener" is the ZMBIO ASSETS addon's client-side Panorama JS, invisible to
	// the server's listener registry (see igameevents.h's CreateEvent comment).
	IGameEvent* pEvent = g_gameEventManager->CreateEvent(args[2], true);
	if (!pEvent)
	{
		ConMsg("zm_fire_client_event: CreateEvent failed for '%s' - event not known (bad name?)\n", args[2]);
		return;
	}

	INetworkMessageInternal* pMsg = g_pNetworkMessages->FindNetworkMessageById(GE_Source1LegacyGameEvent);
	if (!pMsg)
		return;

	CNetMessagePB<CMsgSource1LegacyGameEvent>* data = pMsg->AllocateMessage()->ToPB<CMsgSource1LegacyGameEvent>();
	g_gameEventManager->SerializeEvent(pEvent, data);

	CSingleRecipientFilter filter(pTarget->GetPlayerSlot());
	g_gameEventSystem->PostEventAbstract(-1, false, &filter, pMsg, data, 0);

	delete data;
}

// Same as zm_fire_client_event above, but also sets one float field on the event before sending -
// originally built for a custom Panorama fuel bar HUD. That approach was abandoned: Workshop
// addons published through CS2's in-game Asset Browser only ever bundle a fixed set of folder
// types (cfg, maps [.txt only], materials, models, particles, postprocess, scripts, soundevents,
// sounds) - confirmed by inspecting the full file list of multiple published VPKs - and
// "panorama" is never among them, so a custom Custom UI Manifest panel can never actually reach
// clients this way. Left in place since it's still a generically useful primitive.
CON_COMMAND_F(zm_fire_client_event_float, "<userid> <event_name> <field_name> <value> - Fire a game event with one float field to one client", FCVAR_SPONLY | FCVAR_LINKED_CONCOMMAND)
{
	if (args.ArgC() < 5)
	{
		ConMsg("zm_fire_client_event_float: usage: zm_fire_client_event_float <userid> <event_name> <field_name> <value>\n");
		return;
	}

	CCSPlayerController* pTarget = CCSPlayerController::FromSlot(g_playerManager->GetSlotFromUserId(V_StringToUint16(args[1], 0)).Get());
	if (!pTarget)
	{
		ConMsg("zm_fire_client_event_float: no player for userid %s\n", args[1]);
		return;
	}

	IGameEvent* pEvent = g_gameEventManager->CreateEvent(args[2], true);
	if (!pEvent)
	{
		ConMsg("zm_fire_client_event_float: CreateEvent failed for '%s' - event not known (bad name?)\n", args[2]);
		return;
	}

	pEvent->SetFloat(args[3], V_StringToFloat32(args[4], 0.0f));

	INetworkMessageInternal* pMsg = g_pNetworkMessages->FindNetworkMessageById(GE_Source1LegacyGameEvent);
	if (!pMsg)
		return;

	CNetMessagePB<CMsgSource1LegacyGameEvent>* data = pMsg->AllocateMessage()->ToPB<CMsgSource1LegacyGameEvent>();
	g_gameEventManager->SerializeEvent(pEvent, data);

	CSingleRecipientFilter filter(pTarget->GetPlayerSlot());
	g_gameEventSystem->PostEventAbstract(-1, false, &filter, pMsg, data, 0);

	delete data;
}

// Sends one positioned, colored HUD text line via UM_HudMsg - unlike ClientPrint/HUD_PRINTCENTER
// or PrintToCenterHtml (see BuildFuelBarHtmlLine in EconomyShopPlugin.cs), which are always the
// fixed native center panel and can't be moved. An earlier attempt at this (long since removed)
// produced zero visible output with no error - it cast blindly to the generic engine
// CUserMessageHudMsg (usermessages.pb.h), which has no hold_time field at all, so the client had
// no duration to display it for. CS2 also registers a CS-specific CCSUsrMsg_HudMsg
// (cstrike15_usermessages.pb.h, CS_UM_HudMsg=308) with proper fade_in/fade_out/hold_time fields,
// which is likely what's actually needed - but ToPB<T>() is a blind static_cast with "no validity
// checks" (see netmessage.h), so casting to the wrong one would corrupt memory instead of failing
// cleanly. This checks the resolved message's real ID via GetNetMessageInfo first and only then
// casts to whichever type actually matches, instead of guessing. UM_HudMsg has no HTML/rich-text
// support (it's the classic single-color "game_text"), so the whole line is one color - unlike
// PrintToCenterHtml, only the bar segments can't be tinted separately from the label here.
static void SendPositionedHudLine(CCSPlayerController* pTarget, int iChannel, float flY, const char* pszText, byte r, byte g, byte b)
{
	// FindNetworkMessagePartial("HudMsg") always resolves to the generic engine UM_HudMsg (110) in
	// this build, never the CS-specific CS_UM_HudMsg (308) - confirmed live via the ConMsg below,
	// three attempts in a row. The generic proto has no fade/hold_time fields at all, so it likely
	// has no way to tell the client how long to display text for. Look the CS-specific one up by
	// its exact ID directly instead of relying on the ambiguous partial-name match, so it actually
	// gets a chance to be used if it's registered at all.
	INetworkMessageInternal* pNetMsg = g_pNetworkMessages->FindNetworkMessageById(CS_UM_HudMsg);
	bool bUsingCSSpecific = pNetMsg != nullptr;
	if (!pNetMsg)
		pNetMsg = g_pNetworkMessages->FindNetworkMessagePartial("HudMsg");
	if (!pNetMsg)
	{
		ConMsg("SendPositionedHudLine: no HudMsg network message found at all (neither ID 308 nor partial match)\n");
		return;
	}

	NetMessageInfo_t* pInfo = g_pNetworkMessages->GetNetMessageInfo(pNetMsg);
	int iMsgId = pInfo ? (int)pInfo->m_MessageId : -1;
	ConMsg("SendPositionedHudLine: using message ID %d (CS_UM_HudMsg=308, generic UM_HudMsg=110), found via %s\n", iMsgId, bUsingCSSpecific ? "FindNetworkMessageById(308)" : "FindNetworkMessagePartial fallback");

	CSingleRecipientFilter filter(pTarget->GetPlayerSlot());

	if (iMsgId == CS_UM_HudMsg)
	{
		CNetMessagePB<CCSUsrMsg_HudMsg>* data = pNetMsg->AllocateMessage()->ToPB<CCSUsrMsg_HudMsg>();
		data->set_channel(iChannel);
		data->mutable_pos()->set_x(-1.0f);
		data->mutable_pos()->set_y(flY);
		data->mutable_clr1()->set_r(r);
		data->mutable_clr1()->set_g(g);
		data->mutable_clr1()->set_b(b);
		data->mutable_clr1()->set_a(255);
		data->set_effect(0);
		// A ZERO fade-in time was the only real difference from the working precedent
		// (ClientPrint's CUserMessageTextMsg has no such field at all) - if the client's fade
		// curve never resolves a 0-duration fade to "fully visible", this alone could explain the
		// previous zero-output result. Small nonzero fade in/out instead.
		data->set_fade_in_time(0.15f);
		data->set_fade_out_time(0.15f);
		data->set_hold_time(1.2f);
		data->set_text(pszText);

		g_gameEventSystem->PostEventAbstract(-1, false, &filter, pNetMsg, data, 0);
		delete data;
	}
	else
	{
		CNetMessagePB<CUserMessageHudMsg>* data = pNetMsg->AllocateMessage()->ToPB<CUserMessageHudMsg>();
		data->set_channel(iChannel);
		data->set_x(-1.0f);
		data->set_y(flY);
		data->set_color1((uint32)r << 24 | (uint32)g << 16 | (uint32)b << 8 | 0xFF);
		data->set_color2((uint32)r << 24 | (uint32)g << 16 | (uint32)b << 8 | 0xFF);
		data->set_effect(0);
		data->set_message(pszText);

		g_gameEventSystem->PostEventAbstract(-1, false, &filter, pNetMsg, data, 0);
		delete data;
	}
}

static std::string BuildPlainFuelBarLine(const char* pszLabel, float flPercent)
{
	int iFilled = std::clamp((int)(flPercent / 10.0f + 0.5f), 0, 10);

	std::string strBar;
	for (int i = 0; i < 10; i++)
		strBar += (i < iFilled) ? "\xE2\x96\xA0" : "\xE2\x96\xA1";

	char szLine[300];
	V_snprintf(szLine, sizeof(szLine), "%s  [%s]  %d%%", pszLabel, strBar.c_str(), (int)(flPercent + 0.5f));
	return szLine;
}

// Positioned equivalent of the removed zm_send_fuel_hud (see BuildFuelBarHtmlLine in
// EconomyShopPlugin.cs for the fixed-center, HTML-colored version this sits alongside). Each
// ability gets its own fixed row (channel 1/2/3, a bit further down each time) and its own tier
// color for the whole line, so omitting one when a player doesn't own it just leaves that row
// blank instead of shifting the others. Pass -1 for any percent to omit that line.
CON_COMMAND_F(zm_send_positioned_fuel_hud, "<userid> <jetpack_percent|-1> <exojump_percent|-1> <rocket_percent|-1> - Positioned jetpack/exojump/rocket bars", FCVAR_SPONLY | FCVAR_LINKED_CONCOMMAND)
{
	if (args.ArgC() < 5)
	{
		ConMsg("zm_send_positioned_fuel_hud: usage: zm_send_positioned_fuel_hud <userid> <jetpack_percent|-1> <exojump_percent|-1> <rocket_percent|-1>\n");
		return;
	}

	CCSPlayerController* pTarget = CCSPlayerController::FromSlot(g_playerManager->GetSlotFromUserId(V_StringToUint16(args[1], 0)).Get());
	if (!pTarget)
		return;

	const char* const pszLabels[3] = {"JETPACK FUEL", "EXOJUMP", "ROCKET"};
	const float flPercents[3] = {V_StringToFloat32(args[2], -1.0f), V_StringToFloat32(args[3], -1.0f), V_StringToFloat32(args[4], -1.0f)};
	const float flRowY[3] = {0.65f, 0.70f, 0.75f};

	for (int i = 0; i < 3; i++)
	{
		if (flPercents[i] < 0.0f)
			continue;

		std::string strLine = BuildPlainFuelBarLine(pszLabels[i], flPercents[i]);
		byte r, g, b;
		if (flPercents[i] > 60.0f) { r = 0x4C; g = 0xAF; b = 0x50; }
		else if (flPercents[i] > 25.0f) { r = 0xFF; g = 0xC1; b = 0x07; }
		else { r = 0xF4; g = 0x43; b = 0x36; }

		SendPositionedHudLine(pTarget, i + 1, flRowY[i], strLine.c_str(), r, g, b);
	}
}

// For EconomyShopPlugin's Spitter zombie class ability (acid spit stuns the human it hits). The
// existing SetFrozen/ZM_FreezePlayer machinery (see ZM_CheckFrozenPlayers/ZM_TriggerFreezeExplosion
// above) does something similar but is hardcoded to CS_TEAM_T (zombies only, for the freeze
// grenade) - this is the same idea (MOVETYPE_NONE for a duration, same CHandle+CTimer restore
// pattern) but works on either team.
CON_COMMAND_F(zm_stun_player, "<userid> <duration> - Briefly disable a player's movement", FCVAR_SPONLY | FCVAR_LINKED_CONCOMMAND)
{
	if (args.ArgC() < 3)
		return;

	CCSPlayerController* pTarget = CCSPlayerController::FromSlot(g_playerManager->GetSlotFromUserId(V_StringToUint16(args[1], 0)).Get());
	CCSPlayerPawn* pPawn = pTarget ? pTarget->GetPlayerPawn() : nullptr;

	if (!pPawn || !pPawn->IsAlive())
		return;

	pPawn->SetMoveType(MoveType_t::MOVETYPE_NONE);

	float flDuration = V_StringToFloat32(args[2], 2.0f);
	CHandle<CCSPlayerPawn> hPawn(pPawn);

	CTimer::Create(flDuration, TIMERFLAG_MAP | TIMERFLAG_ROUND, [hPawn]() {
		CCSPlayerPawn* pPawn = hPawn.Get();
		if (pPawn)
			pPawn->SetMoveType(MoveType_t::MOVETYPE_WALK);

		return -1.0f;
	});
}

// Hides an entity by setting its render mode directly (a plain data write, not a native function
// call like SetModel - CS2Fixes has no safe SetModel-on-existing-entity, but this simple field
// write is already used elsewhere in this codebase, e.g. mapmigrations.cpp/playermanager.cpp).
// Lets external plugins (EconomyShopPlugin's FreezeGrenade) hide a native entity (e.g. the real
// decoy_projectile) so a cosmetic replacement model can be shown in its place instead. Server
// console only, same reasoning as zm_mine_kill above.
CON_COMMAND_F(zm_hide_entity, "<entity_index> - Hide an entity (render mode none)", FCVAR_SPONLY | FCVAR_LINKED_CONCOMMAND)
{
	if (args.ArgC() < 2)
	{
		ConMsg("zm_hide_entity: missing <entity_index> argument\n");
		return;
	}

	int iIndex = V_StringToInt32(args[1], -1);
	if (iIndex < 0)
	{
		ConMsg("zm_hide_entity: invalid entity_index '%s'\n", args[1]);
		return;
	}

	CBaseEntity* pRawEnt = (CBaseEntity*)g_pEntitySystem->GetEntityInstance(CEntityIndex(iIndex));
	if (!pRawEnt)
	{
		ConMsg("zm_hide_entity: no entity at index %d\n", iIndex);
		return;
	}

	CBaseModelEntity* pEnt = (CBaseModelEntity*)pRawEnt;
	ConMsg("zm_hide_entity: hiding entity %d (classname '%s'), old render mode %d\n", iIndex, pRawEnt->GetClassname(), (int)pEnt->m_nRenderMode());
	pEnt->m_nRenderMode = kRenderNone;
	ConMsg("zm_hide_entity: new render mode %d\n", (int)pEnt->m_nRenderMode());
}

// Changes an existing entity's model. SetModel on an already-spawned entity is a real native call
// (not a plain data write), and calling it from C# (EconomyShopPlugin) crashed the live server
// twice - see feedback_cssharp_native_entity_crash_risk memory. But CS2Fixes itself already calls
// CBaseModelEntity::SetModel on live player pawns all the time to reskin them into zombie models
// (zombiereborn.cpp's ApplyBaseClassVisuals, leader.cpp) with no issue, so doing it from here
// natively instead of from C# should carry the same low risk as that established, working code.
CON_COMMAND_F(zm_set_entity_model, "<entity_index> <model_path> - Change an entity's model", FCVAR_SPONLY | FCVAR_LINKED_CONCOMMAND)
{
	if (args.ArgC() < 3)
	{
		ConMsg("zm_set_entity_model: usage: zm_set_entity_model <entity_index> <model_path>\n");
		return;
	}

	int iIndex = V_StringToInt32(args[1], -1);
	if (iIndex < 0)
	{
		ConMsg("zm_set_entity_model: invalid entity_index '%s'\n", args[1]);
		return;
	}

	CBaseEntity* pRawEnt = (CBaseEntity*)g_pEntitySystem->GetEntityInstance(CEntityIndex(iIndex));
	if (!pRawEnt)
	{
		ConMsg("zm_set_entity_model: no entity at index %d\n", iIndex);
		return;
	}

	CBaseModelEntity* pEnt = (CBaseModelEntity*)pRawEnt;
	ConMsg("zm_set_entity_model: setting entity %d (classname '%s') model to '%s'\n", iIndex, pRawEnt->GetClassname(), args[2]);
	pEnt->SetModel(args[2]);
}

// EconomyShopPlugin's !zmenu needs to set a player's zombie class from a menu click, but the
// native c_zmclass command (see CON_COMMAND_CHAT_FLAGS in commands.h) has FCVAR_LINKED_CONCOMMAND,
// which the engine refuses to run via a CS# player.ExecuteClientCommand-simulated client command
// ("[InputService] Cannot execute concommand 'c_zmclass', missing required FCVAR flag"). This is a
// separate, plain server-console command (called via Server.ExecuteCommand instead, same pattern
// as zm_set_entity_model/zm_detonate_freeze_grenade above) that does the same preference update
// zmclass_callback does, without going through the client-command path at all.
CON_COMMAND_F(zm_set_zombie_class, "<player_slot> <class_name> - Set a player's preferred zombie class", FCVAR_SPONLY | FCVAR_LINKED_CONCOMMAND)
{
	if (args.ArgC() < 3)
	{
		ConMsg("zm_set_zombie_class: usage: zm_set_zombie_class <player_slot> <class_name>\n");
		return;
	}

	int iSlot = V_StringToInt32(args[1], -1);
	if (iSlot < 0 || iSlot >= MAXPLAYERS)
	{
		ConMsg("zm_set_zombie_class: invalid player_slot '%s'\n", args[1]);
		return;
	}

	std::vector<std::shared_ptr<ZRClass>> vecClasses;
	g_pZRPlayerClassManager->GetZRClassList(CS_TEAM_T, vecClasses, nullptr);

	for (const std::shared_ptr<ZRClass>& pClass : vecClasses)
	{
		if (!V_stricmp(pClass->szClassName.c_str(), args[2]))
		{
			g_pUserPreferencesSystem->SetPreference(iSlot, ZOMBIE_CLASS_KEY_NAME, args[2]);
			ConMsg("zm_set_zombie_class: set slot %d's zombie class to '%s'\n", iSlot, args[2]);
			return;
		}
	}

	ConMsg("zm_set_zombie_class: no zombie class named '%s'\n", args[2]);
}

void ZMMotherZombiesCommand(CCSPlayerController* player)
{
	if (g_ZRRoundState == EZRRoundState::ROUND_START || g_MotherZombies.size() == 0)
	{
		ClientPrint(player, HUD_PRINTTALK, ZM_PREFIX "There are no mother zombies.");
		return;
	}

	bool first = true;
	std::string names = "";
	for (int i = g_MotherZombies.size() - 1; i >= 0; i--)
	{
		if (!g_MotherZombies[i].IsValid())
		{
			g_MotherZombies.erase(g_MotherZombies.begin() + i);
			continue;
		}

		CCSPlayerController* pMZ = CCSPlayerController::FromSlot(g_MotherZombies[i].GetPlayerSlot());
		if (!pMZ)
			continue;

		if (first)
		{
			names = pMZ->GetPlayerName();
			first = false;
		}
		else
		{
			names += ", " + pMZ->GetPlayerName();
		}
	}

	if (first)
		ClientPrint(player, HUD_PRINTTALK, ZM_PREFIX "There are no mother zombies.");
	else
		ClientPrint(player, HUD_PRINTTALK, ZM_PREFIX "Mother zombies: %s", names.c_str());
}

CON_COMMAND_CHAT(zmmotherzombies, "- Print the current mother zombies to chat")
{
	ZMMotherZombiesCommand(player);
}

CON_COMMAND_CHAT(zmmz, "- Print the current mother zombies to chat")
{
	ZMMotherZombiesCommand(player);
}