/**
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * MaNGOS is a full featured server for World of Warcraft, supporting
 * the following clients: 1.12.x, 2.4.3, 3.3.5a, 4.3.4a and 5.4.8
 *
 * Copyright (C) 2005-2026 MaNGOS <https://www.getmangos.eu>
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program. If not, see <https://www.gnu.org/licenses/>.
 *
 * World of Warcraft, and all World of Warcraft or Warcraft art, images,
 * and lore are copyrighted by Blizzard Entertainment, Inc.
 */

/**
 * @file BattleGroundAV.cpp
 * @brief Implementation of Alterac Valley battleground.
 *
 * This file contains the implementation of the Alterac Valley battleground (BattleGroundAV),
 * which features:
 * - Tower and graveyard capture mechanics
 * - Resource point management
 * - Boss encounters and captain interactions
 * - Score-based victory system (first to 1200 points)
 * - Complex objective hierarchy and dependencies
 * - NPC-driven gameplay with multiple factions
 * - Integration with the base BattleGround class
 *
 * Alterac Valley is a large-scale battleground with multiple objectives, NPCs,
 * towers, and graveyards competing for resource control and ultimate victory.
 */

#include "Utilities/Errors.h"
#include "Utilities/Util.h"
#include "Player.h"
#include "BattleGround.h"
#include "BattleGroundAV.h"
#include "BattleGroundMgr.h"
#include "Creature.h"
#include "GameObject.h"
#include "Language.h"
#include "Map.h"
#include "ObjectMgr.h"
#include "WorldPacket.h"
// TODO REMOVE this when graveyard handling for pvp is updated
#include "DBCStores.h"

/**
 * @brief Constructor for BattleGroundAV.
 *
 * Initializes Alterac Valley with default start messages and game state.
 */
BattleGroundAV::BattleGroundAV()
{
    m_StartMessageIds[BG_STARTING_EVENT_FIRST]  = 0;
    m_StartMessageIds[BG_STARTING_EVENT_SECOND] = LANG_BG_AV_START_ONE_MINUTE;
    m_StartMessageIds[BG_STARTING_EVENT_THIRD]  = LANG_BG_AV_START_HALF_MINUTE;
    m_StartMessageIds[BG_STARTING_EVENT_FOURTH] = LANG_BG_AV_HAS_BEGUN;

    for (uint8 i = 0; i < PVP_TEAM_COUNT; ++i)
    {
        for (uint8 j = 0; j < BG_AV_MAX_TURNINS; ++j)
        {
            m_Team_QuestStatus[i][j] = 0;
        }
        for (uint8 j = 0; j < BG_AV_MAX_ASSAULTS; ++j)
        {
            m_AssaultCooldown[i][j] = 0;
            m_AssaultUsed[i][j] = false;
        }
        m_CaptainBuffTimer[i] = BG_AV_BUFF_TIMER_MIN;
        m_GeneralBuffTimer[i] = BG_AV_BUFF_TIMER_MIN;
        m_TroopLevel[i] = BG_AV_TROOPS_BASIC;
    }
}

/**
 * @brief Handles a player death in Alterac Valley.
 *
 * Processes player kill events and updates team scores based on losses.
 * Adjusts reputation scores for each team death.
 *
 * @param player Pointer to the killed player.
 * @param killer Pointer to the player who killed them.
 */
void BattleGroundAV::HandleKillPlayer(Player* player, Player* killer)
{
    if (GetStatus() != STATUS_IN_PROGRESS)
    {
        return;
    }

    BattleGround::HandleKillPlayer(player, killer);
    UpdateScore(GetTeamIndexByTeamId(player->GetTeam()), -1);
}

/**
 * @brief Handles the death of an important creature in Alterac Valley.
 *
 * Processes kills of important NPCs using event-based system:
 * - Boss NPCs (ends battle, grants reputation/honor)
 * - Team captains (removes reinforcements, spawns death events)
 * - Mine bosses (changes mine ownership)
 *
 * Uses creature event index to determine NPC type rather than entry.
 *
 * @param creature Pointer to the killed creature.
 * @param killer Pointer to the player who killed the creature.
 */
void BattleGroundAV::HandleKillUnit(Creature* creature, Player* killer)
{
    DEBUG_LOG("BattleGroundAV: HandleKillUnit %i", creature->GetEntry());
    if (GetStatus() != STATUS_IN_PROGRESS)
    {
        return;
    }
    uint8 event1 = (sBattleGroundMgr.GetCreatureEventIndex(creature->GetGUIDLow())).event1;
    if (event1 == BG_EVENT_NONE)
    {
        return;
    }
    switch (event1)
    {
        case BG_AV_BOSS_A:
            CastSpellOnTeam(BG_AV_BOSS_KILL_QUEST_SPELL, HORDE);   // this is a spell which finishes a quest where a player has to kill the boss
            RewardReputationToTeam(BG_AV_FACTION_H, m_RepBoss, HORDE);
            RewardHonorToTeam(GetBonusHonorFromKill(BG_AV_KILL_BOSS), HORDE);
            SendYellToAll(LANG_BG_AV_A_GENERAL_DEAD, LANG_UNIVERSAL, GetSingleCreatureGuid(BG_AV_HERALD, 0));
            EndBattleGround(HORDE);
            break;
        case BG_AV_BOSS_H:
            CastSpellOnTeam(BG_AV_BOSS_KILL_QUEST_SPELL, ALLIANCE); // this is a spell which finishes a quest where a player has to kill the boss
            RewardReputationToTeam(BG_AV_FACTION_A, m_RepBoss, ALLIANCE);
            RewardHonorToTeam(GetBonusHonorFromKill(BG_AV_KILL_BOSS), ALLIANCE);
            SendYellToAll(LANG_BG_AV_H_GENERAL_DEAD, LANG_UNIVERSAL, GetSingleCreatureGuid(BG_AV_HERALD, 0));
            EndBattleGround(ALLIANCE);
            break;
        case BG_AV_CAPTAIN_A:
            if (IsActiveEvent(BG_AV_NodeEventCaptainDead_A, 0))
            {
                return;
            }
            RewardReputationToTeam(BG_AV_FACTION_H, m_RepCaptain, HORDE);
            RewardHonorToTeam(GetBonusHonorFromKill(BG_AV_KILL_CAPTAIN), HORDE);
            UpdateScore(TEAM_INDEX_ALLIANCE, (-1) * BG_AV_RES_CAPTAIN);
            // spawn destroyed aura
            SpawnEvent(BG_AV_NodeEventCaptainDead_A, 0, true);
            break;
        case BG_AV_CAPTAIN_H:
            if (IsActiveEvent(BG_AV_NodeEventCaptainDead_H, 0))
            {
                return;
            }
            RewardReputationToTeam(BG_AV_FACTION_A, m_RepCaptain, ALLIANCE);
            RewardHonorToTeam(GetBonusHonorFromKill(BG_AV_KILL_CAPTAIN), ALLIANCE);
            UpdateScore(TEAM_INDEX_HORDE, (-1) * BG_AV_RES_CAPTAIN);
            // spawn destroyed aura
            SpawnEvent(BG_AV_NodeEventCaptainDead_H, 0, true);
            break;
        case BG_AV_MINE_BOSSES_NORTH:
            ChangeMineOwner(BG_AV_NORTH_MINE, GetAVTeamIndexByTeamId(killer->GetTeam()));
            break;
        case BG_AV_MINE_BOSSES_SOUTH:
            ChangeMineOwner(BG_AV_SOUTH_MINE, GetAVTeamIndexByTeamId(killer->GetTeam()));
            break;
    }
}

/**
 * @brief Handles quest completion in Alterac Valley.
 *
 * Counts the turn-ins of the repeatable quests for the team:
 * - armor scraps let the smith upgrade the troops at 500, 1000 and 1500;
 * - soldier's, lieutenant's and commander's flesh or medals prepare the
 *   Wing Commanders' air assaults;
 * - soldier's blood or storm crystals prepare the summoning of Lokholar or
 *   Ivus;
 * - mine supplies prepare the ground assault;
 * - hides and tamed mounts prepare the cavalry charge.
 *
 * The scripts of the NPCs read the counts through IsAssaultReady() and
 * launch the assaults through LaunchAssault().
 *
 * @param questid The ID of the completed quest
 * @param player The player who completed the quest
 */
void BattleGroundAV::HandleQuestComplete(uint32 questid, Player* player)
{
    if (GetStatus() != STATUS_IN_PROGRESS)
    {
        return;
    }
    BattleGroundAVTeamIndex teamIdx = GetAVTeamIndexByTeamId(player->GetTeam());
    MANGOS_ASSERT(teamIdx != BG_AV_TEAM_NEUTRAL);

    uint32 reputation = 0;                                  // reputation for the whole team (other reputation must be done in db)
    DEBUG_LOG("BattleGroundAV: Quest %i completed", questid);
    switch (questid)
    {
        case BG_AV_QUEST_A_SCRAPS1:
        case BG_AV_QUEST_A_SCRAPS2:
        case BG_AV_QUEST_H_SCRAPS1:
        case BG_AV_QUEST_H_SCRAPS2:
            // The smith upgrades the troops, see UpgradeTroops().
            m_Team_QuestStatus[teamIdx][BG_AV_TURNIN_SCRAPS] += 20;
            reputation = 1;
            break;
        case BG_AV_QUEST_A_COMMANDER1:
        case BG_AV_QUEST_H_COMMANDER1:
            ++m_Team_QuestStatus[teamIdx][BG_AV_TURNIN_AIR_SOLDIER];
            reputation = 1;
            break;
        case BG_AV_QUEST_A_COMMANDER2:
        case BG_AV_QUEST_H_COMMANDER2:
            ++m_Team_QuestStatus[teamIdx][BG_AV_TURNIN_AIR_LIEUTENANT];
            reputation = 2;
            break;
        case BG_AV_QUEST_A_COMMANDER3:
        case BG_AV_QUEST_H_COMMANDER3:
            ++m_Team_QuestStatus[teamIdx][BG_AV_TURNIN_AIR_COMMANDER];
            reputation = 5;
            break;
        case BG_AV_QUEST_A_BOSS1:
        case BG_AV_QUEST_H_BOSS1:
            m_Team_QuestStatus[teamIdx][BG_AV_TURNIN_WORLD_BOSS] += 5;  // this quest takes five items
            reputation = 5;
            break;
        case BG_AV_QUEST_A_BOSS2:
        case BG_AV_QUEST_H_BOSS2:
            ++m_Team_QuestStatus[teamIdx][BG_AV_TURNIN_WORLD_BOSS];
            reputation = 1;
            break;
        case BG_AV_QUEST_A_NEAR_MINE:
        case BG_AV_QUEST_H_NEAR_MINE:
            ++m_Team_QuestStatus[teamIdx][BG_AV_TURNIN_NEAR_MINE];
            reputation = 2;
            break;
        case BG_AV_QUEST_A_OTHER_MINE:
        case BG_AV_QUEST_H_OTHER_MINE:
            ++m_Team_QuestStatus[teamIdx][BG_AV_TURNIN_FAR_MINE];
            reputation = 3;
            break;
        case BG_AV_QUEST_A_RIDER_HIDE:
        case BG_AV_QUEST_H_RIDER_HIDE:
            ++m_Team_QuestStatus[teamIdx][BG_AV_TURNIN_HIDES];
            reputation = 1;
            break;
        case BG_AV_QUEST_A_RIDER_TAME:
        case BG_AV_QUEST_H_RIDER_TAME:
            ++m_Team_QuestStatus[teamIdx][BG_AV_TURNIN_TAMED];
            reputation = 1;
            break;
        default:
            DEBUG_LOG("BattleGroundAV: Quest %i completed but is not interesting for us", questid);
            return;
    }
    if (reputation)
    {
        RewardReputationToTeam((player->GetTeam() == ALLIANCE) ? BG_AV_FACTION_A : BG_AV_FACTION_H, reputation, player->GetTeam());
    }
}

/**
 * @brief Gets how far a team has come towards an assault.
 *
 * @param team The team.
 * @param turnIn The turn-in counter.
 * @return uint32 The turn-ins counted since the last assault it prepared.
 */
uint32 BattleGroundAV::GetTurnInCount(Team team, BG_AV_TurnIns turnIn) const
{
    if (turnIn >= BG_AV_MAX_TURNINS)
    {
        return 0;
    }
    return m_Team_QuestStatus[GetTeamIndexByTeamId(team)][turnIn];
}

/**
 * @brief Gets how many turn-ins make an assault ready.
 *
 * The goals of the 1.12 quest texts: 90, 60 and 30 for the Wing Commanders,
 * 200 for the summoning, 25 hides and 25 tamed mounts for the cavalry, and
 * 280 supplies (28 turn-ins) from the team's own mine or 70 (7 turn-ins)
 * from the enemy's for the ground assault.
 *
 * @param turnIn The turn-in counter.
 * @return uint32 The goal, or 0 for the armor scraps.
 */
uint32 BattleGroundAV::GetTurnInGoal(BG_AV_TurnIns turnIn)
{
    switch (turnIn)
    {
        case BG_AV_TURNIN_AIR_SOLDIER:
            return 90;
        case BG_AV_TURNIN_AIR_LIEUTENANT:
            return 60;
        case BG_AV_TURNIN_AIR_COMMANDER:
            return 30;
        case BG_AV_TURNIN_WORLD_BOSS:
            return 200;
        case BG_AV_TURNIN_NEAR_MINE:
            return 28;
        case BG_AV_TURNIN_FAR_MINE:
            return 7;
        case BG_AV_TURNIN_HIDES:
        case BG_AV_TURNIN_TAMED:
            return 25;
        default:
            return 0;
    }
}

/**
 * @brief Gets the reputation a player needs to order an assault.
 *
 * Patch 1.6.0: an air assault needs Revered, a cavalry charge Honored. The
 * ground assault needs Honored and the summoning none (VMaNGOS).
 *
 * @param assault The assault.
 * @return ReputationRank The lowest rank that may order it.
 */
ReputationRank BattleGroundAV::GetAssaultReputation(BG_AV_Assaults assault)
{
    switch (assault)
    {
        case BG_AV_ASSAULT_CAVALRY:
        case BG_AV_ASSAULT_GROUND:
            return REP_HONORED;
        case BG_AV_ASSAULT_WORLD_BOSS:
            return REP_NEUTRAL;
        default:
            return REP_REVERED;
    }
}

/**
 * @brief Checks if a team can launch an assault now.
 *
 * The beacon and the fleet of a Wing Commander share his turn-ins. The
 * ground assault needs the supplies of either mine.
 *
 * @param team The team.
 * @param assault The assault.
 * @return true If the turn-ins are done, the assault is off cooldown and,
 * if it happens once a game, not yet used.
 */
bool BattleGroundAV::IsAssaultReady(Team team, BG_AV_Assaults assault) const
{
    if (assault >= BG_AV_MAX_ASSAULTS)
    {
        return false;
    }
    PvpTeamIndex teamIdx = GetTeamIndexByTeamId(team);
    if (m_AssaultCooldown[teamIdx][assault] || m_AssaultUsed[teamIdx][assault])
    {
        return false;
    }

    uint32 const* turnIns = m_Team_QuestStatus[teamIdx];
    switch (assault)
    {
        case BG_AV_ASSAULT_BEACON_SOLDIER:
        case BG_AV_ASSAULT_FLEET_SOLDIER:
            return turnIns[BG_AV_TURNIN_AIR_SOLDIER] >= GetTurnInGoal(BG_AV_TURNIN_AIR_SOLDIER);
        case BG_AV_ASSAULT_BEACON_LIEUTENANT:
        case BG_AV_ASSAULT_FLEET_LIEUTENANT:
            return turnIns[BG_AV_TURNIN_AIR_LIEUTENANT] >= GetTurnInGoal(BG_AV_TURNIN_AIR_LIEUTENANT);
        case BG_AV_ASSAULT_BEACON_COMMANDER:
        case BG_AV_ASSAULT_FLEET_COMMANDER:
            return turnIns[BG_AV_TURNIN_AIR_COMMANDER] >= GetTurnInGoal(BG_AV_TURNIN_AIR_COMMANDER);
        case BG_AV_ASSAULT_CAVALRY:
            return turnIns[BG_AV_TURNIN_HIDES] >= GetTurnInGoal(BG_AV_TURNIN_HIDES) &&
                   turnIns[BG_AV_TURNIN_TAMED] >= GetTurnInGoal(BG_AV_TURNIN_TAMED);
        case BG_AV_ASSAULT_GROUND:
            return turnIns[BG_AV_TURNIN_NEAR_MINE] >= GetTurnInGoal(BG_AV_TURNIN_NEAR_MINE) ||
                   turnIns[BG_AV_TURNIN_FAR_MINE] >= GetTurnInGoal(BG_AV_TURNIN_FAR_MINE);
        case BG_AV_ASSAULT_WORLD_BOSS:
            return turnIns[BG_AV_TURNIN_WORLD_BOSS] >= GetTurnInGoal(BG_AV_TURNIN_WORLD_BOSS);
        default:
            return false;
    }
}

/**
 * @brief Launches an assault.
 *
 * Spends the turn-ins that made it ready. A beacon, the ground assault and
 * the cavalry can be launched again after half an hour; a Wing Commander's
 * fleet and the summoning only once a game.
 *
 * @param team The team.
 * @param assault The assault.
 * @return true If the assault was ready and is now launched.
 */
bool BattleGroundAV::LaunchAssault(Team team, BG_AV_Assaults assault)
{
    if (GetStatus() != STATUS_IN_PROGRESS || !IsAssaultReady(team, assault))
    {
        return false;
    }

    PvpTeamIndex teamIdx = GetTeamIndexByTeamId(team);
    uint32* turnIns = m_Team_QuestStatus[teamIdx];
    switch (assault)
    {
        case BG_AV_ASSAULT_BEACON_SOLDIER:
        case BG_AV_ASSAULT_FLEET_SOLDIER:
            turnIns[BG_AV_TURNIN_AIR_SOLDIER] = 0;
            break;
        case BG_AV_ASSAULT_BEACON_LIEUTENANT:
        case BG_AV_ASSAULT_FLEET_LIEUTENANT:
            turnIns[BG_AV_TURNIN_AIR_LIEUTENANT] = 0;
            break;
        case BG_AV_ASSAULT_BEACON_COMMANDER:
        case BG_AV_ASSAULT_FLEET_COMMANDER:
            turnIns[BG_AV_TURNIN_AIR_COMMANDER] = 0;
            break;
        case BG_AV_ASSAULT_CAVALRY:
            turnIns[BG_AV_TURNIN_HIDES] = 0;
            turnIns[BG_AV_TURNIN_TAMED] = 0;
            break;
        case BG_AV_ASSAULT_GROUND:
            turnIns[BG_AV_TURNIN_NEAR_MINE] = 0;
            turnIns[BG_AV_TURNIN_FAR_MINE] = 0;
            break;
        case BG_AV_ASSAULT_WORLD_BOSS:
            turnIns[BG_AV_TURNIN_WORLD_BOSS] = 0;
            break;
        default:
            return false;
    }

    switch (assault)
    {
        case BG_AV_ASSAULT_FLEET_SOLDIER:
        case BG_AV_ASSAULT_FLEET_LIEUTENANT:
        case BG_AV_ASSAULT_FLEET_COMMANDER:
        case BG_AV_ASSAULT_WORLD_BOSS:
            m_AssaultUsed[teamIdx][assault] = true;
            break;
        default:
            m_AssaultCooldown[teamIdx][assault] = BG_AV_ASSAULT_COOLDOWN;
            break;
    }
    DEBUG_LOG("BattleGroundAV: team %u launched assault %u", uint32(team), uint32(assault));
    return true;
}

/**
 * @brief Gets the level of a team's troops.
 *
 * @param team The team.
 * @return BG_AV_TroopLevels The level the troops were upgraded to.
 */
BG_AV_TroopLevels BattleGroundAV::GetTroopLevel(Team team) const
{
    return m_TroopLevel[GetTeamIndexByTeamId(team)];
}

/**
 * @brief Gets how many armor scraps a team needs in all to upgrade its
 * troops to a level.
 *
 * @param level The level.
 * @return uint32 500 for seasoned, 1000 for veteran and 1500 for champion
 * troops (25, 50 and 75 turn-ins).
 */
uint32 BattleGroundAV::GetTroopUpgradeScraps(BG_AV_TroopLevels level)
{
    return uint32(level) * 500;
}

/**
 * @brief Checks if a team has the armor scraps for its next upgrade.
 *
 * @param team The team.
 * @return true If the troops are not champions yet and the scraps are in.
 */
bool BattleGroundAV::CanUpgradeTroops(Team team) const
{
    PvpTeamIndex teamIdx = GetTeamIndexByTeamId(team);
    if (m_TroopLevel[teamIdx] >= BG_AV_TROOPS_CHAMPION)
    {
        return false;
    }
    BG_AV_TroopLevels next = BG_AV_TroopLevels(m_TroopLevel[teamIdx] + 1);
    return m_Team_QuestStatus[teamIdx][BG_AV_TURNIN_SCRAPS] >= GetTroopUpgradeScraps(next);
}

/**
 * @brief Upgrades a team's troops to the next level.
 *
 * The smith does it when a player of honored standing asks. The defenders
 * of the team's graveyards are replaced by the upgraded ones and, since
 * patch 1.11, the General's Warcry grows with them.
 *
 * @param team The team.
 * @return true If the troops were upgraded.
 */
bool BattleGroundAV::UpgradeTroops(Team team)
{
    if (GetStatus() != STATUS_IN_PROGRESS || !CanUpgradeTroops(team))
    {
        return false;
    }

    BattleGroundAVTeamIndex teamIdx = GetAVTeamIndexByTeamId(team);
    m_TroopLevel[teamIdx] = BG_AV_TroopLevels(m_TroopLevel[teamIdx] + 1);
    DEBUG_LOG("BattleGroundAV: team %u upgraded its troops to level %u", uint32(team), uint32(m_TroopLevel[teamIdx]));

    for (BG_AV_Nodes i = BG_AV_NODES_FIRSTAID_STATION; i <= BG_AV_NODES_FROSTWOLF_HUT; ++i)
    {
        if (m_Nodes[i].Owner == teamIdx && m_Nodes[i].State == POINT_CONTROLLED)
        {
            PopulateNode(i);
        }
    }

    CastGeneralsWarcry(team);
    m_GeneralBuffTimer[teamIdx] = urand(BG_AV_BUFF_TIMER_MIN, BG_AV_BUFF_TIMER_MAX);
    return true;
}

/**
 * @brief Rewards a team for bringing a Wing Commander home safely.
 *
 * @param team The team the commander belongs to.
 */
void BattleGroundAV::HandleWingCommanderRescued(Team team)
{
    if (GetStatus() != STATUS_IN_PROGRESS)
    {
        return;
    }
    RewardHonorToTeam(GetBonusHonorFromKill(BG_AV_KILL_GET_COMMANDER), team);
}

/**
 * @brief Casts the General's Warcry of the team's troop level on the team.
 *
 * Patch 1.11: once the troops are upgraded, the General periodically raises
 * the damage of his team by 10, 20 or 30 percent. A higher rank replaces
 * the lower ones, so that they never stack.
 *
 * @param team The team.
 */
void BattleGroundAV::CastGeneralsWarcry(Team team)
{
    static uint32 const warcry[] =
    {
        0,
        BG_AV_SPELL_GENERALS_WARCRY_1,
        BG_AV_SPELL_GENERALS_WARCRY_2,
        BG_AV_SPELL_GENERALS_WARCRY_3
    };

    uint32 spellId = warcry[GetTroopLevel(team)];
    if (!spellId)
    {
        return;
    }

    for (BattleGroundPlayerMap::const_iterator itr = m_Players.begin(); itr != m_Players.end(); ++itr)
    {
        if (itr->second.OfflineRemoveTime)
        {
            continue;
        }
        Player* plr = sObjectMgr.GetPlayer(itr->first);
        if (!plr)
        {
            continue;
        }
        Team plrTeam = itr->second.PlayerTeam ? itr->second.PlayerTeam : plr->GetTeam();
        if (plrTeam != team)
        {
            continue;
        }
        for (uint8 rank = BG_AV_TROOPS_SEASONED; rank <= BG_AV_TROOPS_CHAMPION; ++rank)
        {
            if (warcry[rank] != spellId)
            {
                plr->RemoveAurasDueToSpell(warcry[rank]);
            }
        }
        plr->CastSpell(plr, spellId, true);
    }
    SendMessageToAll(team == ALLIANCE ? LANG_BG_AV_A_GENERAL_BUFF : LANG_BG_AV_H_GENERAL_BUFF,
                     team == ALLIANCE ? CHAT_MSG_BG_SYSTEM_ALLIANCE : CHAT_MSG_BG_SYSTEM_HORDE);
}

/**
 * @brief Casts the periodic buffs of the Captains and the Generals.
 *
 * Patch 1.11: every few minutes, each Captain still alive gives her or his
 * team 20% more hit points, and each General his Warcry once the troops are
 * upgraded. The General lives as long as the battle goes on.
 *
 * @param diff The time since the last update, in milliseconds.
 */
void BattleGroundAV::UpdateBuffs(uint32 diff)
{
    for (uint8 i = 0; i < PVP_TEAM_COUNT; ++i)
    {
        Team team = (i == TEAM_INDEX_ALLIANCE) ? ALLIANCE : HORDE;

        if (m_CaptainBuffTimer[i] > diff)
        {
            m_CaptainBuffTimer[i] -= diff;
        }
        else
        {
            m_CaptainBuffTimer[i] = urand(BG_AV_BUFF_TIMER_MIN, BG_AV_BUFF_TIMER_MAX);
            if (!IsActiveEvent(BG_AV_NodeEventCaptainDead_A + i, 0))
            {
                bool alliance = (team == ALLIANCE);
                CastSpellOnTeam(alliance ? BG_AV_SPELL_STORMPIKES_SALVATION : BG_AV_SPELL_FURY_OF_THE_FROSTWOLF, team);
                SendYellToAll(alliance ? LANG_BG_AV_A_CAPTAIN_BUFF : LANG_BG_AV_H_CAPTAIN_BUFF, LANG_UNIVERSAL,
                              GetSingleCreatureGuid(alliance ? BG_AV_CAPTAIN_A : BG_AV_CAPTAIN_H, 0));
            }
        }

        if (m_GeneralBuffTimer[i] > diff)
        {
            m_GeneralBuffTimer[i] -= diff;
        }
        else
        {
            m_GeneralBuffTimer[i] = urand(BG_AV_BUFF_TIMER_MIN, BG_AV_BUFF_TIMER_MAX);
            CastGeneralsWarcry(team);
        }

        for (uint8 assault = 0; assault < BG_AV_MAX_ASSAULTS; ++assault)
        {
            if (m_AssaultCooldown[i][assault] > diff)
            {
                m_AssaultCooldown[i][assault] -= diff;
            }
            else
            {
                m_AssaultCooldown[i][assault] = 0;
            }
        }
    }
}

/**
 * @brief Updates team score in Alterac Valley.
 *
 * Tracks the reinforcement points: negative points remove reinforcements,
 * positive points add them. Reinforcements came with patch 2.3: in 1.12 they
 * neither end the battle nor are shown to the client (only a general's death
 * ends it), so the score just stops at 0.
 *
 * @param teamIdx The team index to update
 * @param points The points to add (negative removes reinforcements)
 */
void BattleGroundAV::UpdateScore(PvpTeamIndex teamIdx, int32 points)
{
    // note: to remove reinforcements points must be negative, for adding reinforcements points must be positive
    MANGOS_ASSERT(teamIdx == TEAM_INDEX_ALLIANCE || teamIdx == TEAM_INDEX_HORDE);
    m_TeamScores[teamIdx] += points;                      // m_TeamScores is int32 - so no problems here

    if (m_TeamScores[teamIdx] < 0)
    {
        m_TeamScores[teamIdx] = 0;
    }
    // must be called here, else it could display a negative value
    UpdateWorldState(((teamIdx == TEAM_INDEX_HORDE) ? BG_AV_Horde_Score : BG_AV_Alliance_Score), m_TeamScores[teamIdx]);
}

/**
 * @brief Updates Alterac Valley battleground state.
 *
 * Processes timed events:
 * - Mine resource generation and reclamation
 * - Node capture timers and destruction
 * - The Captains' and Generals' buffs, and the assault cooldowns
 * - Base class update for core functionality
 *
 * @param diff Time difference since last update in milliseconds
 */
void BattleGroundAV::Update(uint32 diff)
{
    BattleGround::Update(diff);

    if (GetStatus() != STATUS_IN_PROGRESS)
    {
        return;
    }

    // add points from mine owning, and look if the neutral team can reclaim the mine
    for (uint8 mine = 0; mine < BG_AV_MAX_MINES; ++mine)
    {
        if (m_Mine_Owner[mine] != BG_AV_TEAM_NEUTRAL)
        {
            m_Mine_Timer[mine] -= diff;
            if (m_Mine_Timer[mine] <= 0)
            {
                UpdateScore(PvpTeamIndex(m_Mine_Owner[mine]), WORLD_STATE_ADD);
                m_Mine_Timer[mine] = BG_AV_MINE_TICK_TIMER;
            }

            if (m_Mine_Reclaim_Timer[mine] > diff)
            {
                m_Mine_Reclaim_Timer[mine] -= diff;
            }
            else
            {
                ChangeMineOwner(mine, BG_AV_TEAM_NEUTRAL);
            }
        }
    }

    // looks for all timers of nodes and destroy the building (for graveyards the building wont get destroyed, it goes just to the other team
    for (BG_AV_Nodes i = BG_AV_NODES_FIRSTAID_STATION; i < BG_AV_NODES_MAX; ++i)
    {
        if (m_Nodes[i].State == POINT_ASSAULTED)
        {
            if (m_Nodes[i].Timer > diff)
            {
                m_Nodes[i].Timer -= diff;
            }
            else
            {
                EventPlayerDestroyedPoint(i);
            }
        }
    }

    UpdateBuffs(diff);
}

/**
 * @brief Opens doors and starts Alterac Valley battle.
 *
 * Shows team scores and opens the main doors.
 * Called when the countdown completes.
 */
void BattleGroundAV::StartingEventOpenDoors()
{
    UpdateWorldState(BG_AV_SHOW_H_SCORE, WORLD_STATE_ADD);
    UpdateWorldState(BG_AV_SHOW_A_SCORE, WORLD_STATE_ADD);

    OpenDoorEvent(BG_EVENT_DOOR);
    LoadCaptainGrids();
}

/**
 * @brief Loads the grids of the two Captains for the rest of the battle.
 *
 * A Captain yells her or his buff to the whole battleground, which needs the
 * Captain on the map even when no player has come near the bunker yet.
 * Battleground maps never unload a grid.
 */
void BattleGroundAV::LoadCaptainGrids()
{
    CreatureDataMap const* creatures = sObjectMgr.GetCreatureDataMap();
    for (CreatureDataMap::const_iterator itr = creatures->begin(); itr != creatures->end(); ++itr)
    {
        if (itr->second.mapid != GetMapId())
        {
            continue;
        }

        uint8 event1 = sBattleGroundMgr.GetCreatureEventIndex(itr->first).event1;
        if (event1 == BG_AV_CAPTAIN_A || event1 == BG_AV_CAPTAIN_H)
        {
            GetBgMap()->ForceLoadGrid(itr->second.posX, itr->second.posY);
        }
    }
}

/**
 * @brief Adds a player to Alterac Valley.
 *
 * Creates AV-specific score tracking for the player
 * and adds them to the battleground.
 *
 * @param plr The player to add
 */
void BattleGroundAV::AddPlayer(Player* plr)
{
    BattleGround::AddPlayer(plr);
    // create score and add it to map, default values are set in constructor
    BattleGroundAVScore* sc = new BattleGroundAVScore;
    m_PlayerScores[plr->GetObjectGuid()] = sc;
}

/**
 * @brief Ends Alterac Valley battleground.
 *
 * Calculates and distributes rewards based on:
 * - Surviving towers (bonus honor/reputation)
 * - Controlled graveyards (reputation bonus)
 * - Controlled mines (reputation bonus)
 * - Surviving captains (honor/reputation bonus)
 * - Map completion bonus
 *
 * @param winner The winning team
 */
void BattleGroundAV::EndBattleGround(Team winner)
{
    // calculate bonuskills for both teams:
    uint32 tower_survived[PVP_TEAM_COUNT]  = {0, 0};
    uint32 graves_owned[PVP_TEAM_COUNT]    = {0, 0};
    uint32 mines_owned[PVP_TEAM_COUNT]     = {0, 0};
    // towers all not destroyed:
    for (BG_AV_Nodes i = BG_AV_NODES_DUNBALDAR_SOUTH; i <= BG_AV_NODES_STONEHEART_BUNKER; ++i)
    {
        if (m_Nodes[i].State == POINT_CONTROLLED)
        {
            if (m_Nodes[i].TotalOwner == BG_AV_TEAM_ALLIANCE)
            {
                ++tower_survived[TEAM_INDEX_ALLIANCE];
            }
        }
    }

    for (BG_AV_Nodes i = BG_AV_NODES_ICEBLOOD_TOWER; i <= BG_AV_NODES_FROSTWOLF_WTOWER; ++i)
    {
        if (m_Nodes[i].State == POINT_CONTROLLED)
        {
            if (m_Nodes[i].TotalOwner == BG_AV_TEAM_HORDE)
            {
                ++tower_survived[TEAM_INDEX_HORDE];
            }
        }
    }

    // graves all controlled
    for (BG_AV_Nodes i = BG_AV_NODES_FIRSTAID_STATION; i < BG_AV_NODES_MAX; ++i)
    {
        if (m_Nodes[i].State == POINT_CONTROLLED && m_Nodes[i].Owner != BG_AV_TEAM_NEUTRAL)
        {
            ++graves_owned[m_Nodes[i].Owner];
        }
    }

    for (uint8 i = 0; i < BG_AV_MAX_MINES; ++i)
    {
        if (m_Mine_Owner[i] != BG_AV_TEAM_NEUTRAL)
        {
            ++mines_owned[m_Mine_Owner[i]];
        }
    }

    // now we have the values give the honor/reputation to the teams:
    Team team[PVP_TEAM_COUNT]      = { ALLIANCE, HORDE };
    uint32 faction[PVP_TEAM_COUNT]   = { BG_AV_FACTION_A, BG_AV_FACTION_H };
    for (uint8 i = 0; i < PVP_TEAM_COUNT; ++i)
    {
        if (tower_survived[i])
        {
            RewardReputationToTeam(faction[i], tower_survived[i] * m_RepSurviveTower, team[i]);
            RewardHonorToTeam(GetBonusHonorFromKill(tower_survived[i] * BG_AV_KILL_SURVIVING_TOWER), team[i]);
        }
        DEBUG_LOG("BattleGroundAV: EndbattleGround: bgteam: %u towers:%u honor:%u rep:%u", i, tower_survived[i], GetBonusHonorFromKill(tower_survived[i] * BG_AV_KILL_SURVIVING_TOWER), tower_survived[i] * BG_AV_REP_SURVIVING_TOWER);
        if (graves_owned[i])
        {
            RewardReputationToTeam(faction[i], graves_owned[i] * m_RepOwnedGrave, team[i]);
        }
        if (mines_owned[i])
        {
            RewardReputationToTeam(faction[i], mines_owned[i] * m_RepOwnedMine, team[i]);
        }
        // captain survived?:
        if (!IsActiveEvent(BG_AV_NodeEventCaptainDead_A + GetTeamIndexByTeamId(team[i]), 0))
        {
            RewardReputationToTeam(faction[i], m_RepSurviveCaptain, team[i]);
            RewardHonorToTeam(GetBonusHonorFromKill(BG_AV_KILL_SURVIVING_CAPTAIN), team[i]);
        }
    }

    // both teams:
    if (m_HonorMapComplete)
    {
        RewardHonorToTeam(m_HonorMapComplete, ALLIANCE);
        RewardHonorToTeam(m_HonorMapComplete, HORDE);
    }
    BattleGround::EndBattleGround(winner);
}

/**
 * @brief Handles area trigger in Alterac Valley.
 *
 * Processes team-specific area triggers:
 * - Alliance-only areas (removes Horde players)
 * - Horde-only areas (removes Alliance players)
 *
 * Note: Official implementation uses gameobject spells
 *
 * @param source The player triggering the area
 * @param trigger The trigger ID
 * @return true if trigger was handled, false otherwise
 */
bool BattleGroundAV::HandleAreaTrigger(Player* source, uint32 trigger)
{
    // this is wrong way to implement these things. On official it done by gameobject spell cast.
    switch (trigger)
    {
        case 95:
        case 2608:
            if (source->GetTeam() != ALLIANCE)
            {
                source->GetSession()->SendNotification(LANG_BATTLEGROUND_ONLY_ALLIANCE_USE);
            }
            else
            {
                source->LeaveBattleground();
            }
            break;
        case 2606:
            if (source->GetTeam() != HORDE)
            {
                source->GetSession()->SendNotification(LANG_BATTLEGROUND_ONLY_HORDE_USE);
            }
            else
            {
                source->LeaveBattleground();
            }
            break;
        default:
            return false;
    }
    return true;
}

/**
 * @brief Updates a player's score in Alterac Valley.
 *
 * Tracks AV-specific achievements like graveyards and towers assaulted/defended,
 * as well as secondary objectives. Also handles generic battle ground score updates.
 *
 * @param source Pointer to the player.
 * @param type The score type to update (SCORE_GRAVEYARDS_ASSAULTED, etc.).
 * @param value The value to add to the score.
 */
void BattleGroundAV::UpdatePlayerScore(Player* source, uint32 type, uint32 value)
{
    BattleGroundScoreMap::iterator itr = m_PlayerScores.find(source->GetObjectGuid());
    if (itr == m_PlayerScores.end())                        // player not found...
    {
        return;
    }

    switch (type)
    {
        case SCORE_GRAVEYARDS_ASSAULTED:
            ((BattleGroundAVScore*)itr->second)->GraveyardsAssaulted += value;
            break;
        case SCORE_GRAVEYARDS_DEFENDED:
            ((BattleGroundAVScore*)itr->second)->GraveyardsDefended += value;
            break;
        case SCORE_TOWERS_ASSAULTED:
            ((BattleGroundAVScore*)itr->second)->TowersAssaulted += value;
            break;
        case SCORE_TOWERS_DEFENDED:
            ((BattleGroundAVScore*)itr->second)->TowersDefended += value;
            break;
        case SCORE_SECONDARY_OBJECTIVES:
            ((BattleGroundAVScore*)itr->second)->SecondaryObjectives += value;
            break;
        default:
            BattleGround::UpdatePlayerScore(source, type, value);
            break;
    }
}

/**
 * @brief Processes when a player destroys a point (tower/graveyard).
 *
 * Handles the destruction of controlled objectives, changing ownership,
 * despawning banners, and populating the node with neutral creatures.
 *
 * @param node The node index that was destroyed.
 */
void BattleGroundAV::EventPlayerDestroyedPoint(BG_AV_Nodes node)
{
    DEBUG_LOG("BattleGroundAV: player destroyed point node %i", node);

    MANGOS_ASSERT(m_Nodes[node].Owner != BG_AV_TEAM_NEUTRAL);
    PvpTeamIndex ownerTeamIdx = PvpTeamIndex(m_Nodes[node].Owner);
    Team ownerTeam = ownerTeamIdx == TEAM_INDEX_ALLIANCE ? ALLIANCE : HORDE;

    // despawn banner
    DestroyNode(node);
    PopulateNode(node);
    UpdateNodeWorldState(node);

    if (IsTower(node))
    {
        uint8 tmp = node - BG_AV_NODES_DUNBALDAR_SOUTH;
        // despawn marshal (one of those guys protecting the boss)
        SpawnEvent(BG_AV_MARSHAL_A_SOUTH + tmp, 0, false);

        UpdateScore(GetOtherTeamIndex(ownerTeamIdx), (-1) * BG_AV_RES_TOWER);
        RewardReputationToTeam((ownerTeam == ALLIANCE) ? BG_AV_FACTION_A : BG_AV_FACTION_H, m_RepTowerDestruction, ownerTeam);
        RewardHonorToTeam(GetBonusHonorFromKill(BG_AV_KILL_TOWER), ownerTeam);
        SendYell2ToAll(LANG_BG_AV_TOWER_TAKEN, LANG_UNIVERSAL, GetSingleCreatureGuid(BG_AV_HERALD, 0), GetNodeName(node), (ownerTeam == ALLIANCE) ? LANG_BG_ALLY : LANG_BG_HORDE);
    }
    else
    {
        SendYell2ToAll(LANG_BG_AV_GRAVE_TAKEN, LANG_UNIVERSAL, GetSingleCreatureGuid(BG_AV_HERALD, 0), GetNodeName(node), (ownerTeam == ALLIANCE) ? LANG_BG_ALLY : LANG_BG_HORDE);
    }

    // "Towers and Bunkers" / "Alterac Valley Graveyards" for the team that took the point
    if (IsTower(node))
    {
        CompleteQuestForAll((ownerTeam == ALLIANCE) ? BG_AV_QUEST_A_TOWER : BG_AV_QUEST_H_TOWER);
    }
    else
    {
        CompleteQuestForAll((ownerTeam == ALLIANCE) ? BG_AV_QUEST_A_GRAVEYARD : BG_AV_QUEST_H_GRAVEYARD);
    }
}

/**
 * @brief Changes ownership of an Alterac Valley mine.
 *
 * Updates mine ownership state, refreshes mine-related world states, spawns the
 * correct mine events for the new owner, and announces the capture when a team
 * successfully takes control.
 *
 * @param mine The mine index to update.
 * @param teamIdx The team that will own the mine after the change.
 */
void BattleGroundAV::ChangeMineOwner(uint8 mine, BattleGroundAVTeamIndex teamIdx)
{
    m_Mine_Timer[mine] = BG_AV_MINE_TICK_TIMER;
    // mine=0 northmine, mine=1 southmine
    // TODO changing the owner should result in setting respawntime to infinite for current creatures (they should fight the new ones), spawning new mine owners creatures and changing the chest - objects so that the current owning team can use them
    MANGOS_ASSERT(mine == BG_AV_NORTH_MINE || mine == BG_AV_SOUTH_MINE);
    if (m_Mine_Owner[mine] == teamIdx)
    {
        return;
    }

    m_Mine_PrevOwner[mine] = m_Mine_Owner[mine];
    m_Mine_Owner[mine] = teamIdx;

    SendMineWorldStates(mine);

    SpawnEvent(BG_AV_MINE_EVENT + mine, teamIdx, true);
    SpawnEvent(BG_AV_MINE_BOSSES + mine, teamIdx, true);

    if (teamIdx != BG_AV_TEAM_NEUTRAL)
    {
        PlaySoundToAll((teamIdx == BG_AV_TEAM_ALLIANCE) ? BG_AV_SOUND_ALLIANCE_GOOD : BG_AV_SOUND_HORDE_GOOD);
        m_Mine_Reclaim_Timer[mine] = BG_AV_MINE_RECLAIM_TIMER;
        SendYell2ToAll(LANG_BG_AV_MINE_TAKEN , LANG_UNIVERSAL, GetSingleCreatureGuid(BG_AV_HERALD, 0),
            (teamIdx == BG_AV_TEAM_ALLIANCE) ? LANG_BG_ALLY : LANG_BG_HORDE,
            (mine == BG_AV_NORTH_MINE) ? LANG_BG_AV_MINE_NORTH : LANG_BG_AV_MINE_SOUTH);

        // "Capture a Mine"
        CompleteQuestForAll((teamIdx == BG_AV_TEAM_ALLIANCE) ? BG_AV_QUEST_A_MINE : BG_AV_QUEST_H_MINE);
    }
}

/**
 * @brief Gives every player in the battleground who has the quest (and has
 * not completed it) the credit for its objectives.
 *
 * The Alterac Valley objective quests need one credit marker each, given to
 * the whole team when a tower, graveyard or mine is taken.
 *
 * @param questId The quest.
 */
void BattleGroundAV::CompleteQuestForAll(uint32 questId)
{
    Quest const* quest = sObjectMgr.GetQuestTemplate(questId);
    if (!quest)
    {
        return;
    }

    for (BattleGroundPlayerMap::const_iterator itr = m_Players.begin(); itr != m_Players.end(); ++itr)
    {
        if (itr->second.OfflineRemoveTime)
        {
            continue;
        }

        Player* plr = sObjectMgr.GetPlayer(itr->first);
        if (!plr || plr->GetQuestStatus(questId) != QUEST_STATUS_INCOMPLETE)
        {
            continue;
        }

        for (int i = 0; i < QUEST_OBJECTIVES_COUNT; ++i)
        {
            if (quest->ReqCreatureOrGOId[i] <= 0)
            {
                continue;
            }

            for (uint32 count = 0; count < quest->ReqCreatureOrGOCount[i]; ++count)
            {
                plr->KilledMonsterCredit(uint32(quest->ReqCreatureOrGOId[i]));
            }
        }
    }
}

/**
 * @brief Checks whether a player can interact with a mine quest object.
 *
 * Validates ownership of the north or south mine against the player's team.
 * Non-mine objects are treated as valid.
 *
 * @param GOId The game object entry identifier.
 * @param team The player's team.
 * @return true if the player can use the quest object; otherwise, false.
 */
bool BattleGroundAV::PlayerCanDoMineQuest(int32 GOId, Team team)
{
    if (GOId == BG_AV_OBJECTID_MINE_N)
    {
        return (m_Mine_Owner[BG_AV_NORTH_MINE] == GetAVTeamIndexByTeamId(team));
    }
    if (GOId == BG_AV_OBJECTID_MINE_S)
    {
        return (m_Mine_Owner[BG_AV_SOUTH_MINE] == GetAVTeamIndexByTeamId(team));
    }
    return true;                                            // cause it's no mine'object it is ok if this is true
}

/// will spawn and despawn creatures around a node
/// more a wrapper around spawnevent cause graveyards are special
void BattleGroundAV::PopulateNode(BG_AV_Nodes node)
{
    BattleGroundAVTeamIndex teamIdx = m_Nodes[node].Owner;
    if (IsGrave(node) && teamIdx != BG_AV_TEAM_NEUTRAL)
    {
        uint32 graveDefenderType = m_TroopLevel[teamIdx];

        if (m_Nodes[node].State == POINT_CONTROLLED) // we can spawn the current owner event
        {
            SpawnEvent(BG_AV_NODES_MAX + node, teamIdx * BG_AV_MAX_GRAVETYPES + graveDefenderType, true);
        }
        else // we despawn the event from the prevowner
        {
            SpawnEvent(BG_AV_NODES_MAX + node, m_Nodes[node].PrevOwner * BG_AV_MAX_GRAVETYPES + graveDefenderType, false);
        }
    }
    SpawnEvent(node, (teamIdx * BG_AV_MAX_STATES) + m_Nodes[node].State, true);
}

/// called when using a banner
void BattleGroundAV::EventPlayerClickedOnFlag(Player* source, GameObject* target_obj)
{
    if (GetStatus() != STATUS_IN_PROGRESS)
    {
        return;
    }
    DEBUG_LOG("BattleGroundAV: using gameobject %i", target_obj->GetEntry());
    uint8 event = (sBattleGroundMgr.GetGameObjectEventIndex(target_obj->GetGUIDLow())).event1;
    if (event >= BG_AV_NODES_MAX)                           // not a node
    {
        return;
    }
    BG_AV_Nodes node = BG_AV_Nodes(event);
    switch ((sBattleGroundMgr.GetGameObjectEventIndex(target_obj->GetGUIDLow())).event2 % BG_AV_MAX_STATES)
    {
        case POINT_CONTROLLED:
            EventPlayerAssaultsPoint(source, node);
            break;
        case POINT_ASSAULTED:
            EventPlayerDefendsPoint(source, node);
            break;
        default:
            break;
    }
}

/**
 * @brief Handles when a player defends a point in Alterac Valley.
 *
 * Processes the successful defense of towers and graveyards, updating node ownership,
 * populating defenders, sending announcements, and updating player scores.
 *
 * @param player Pointer to the player defending the point.
 * @param node The node index being defended.
 */
void BattleGroundAV::EventPlayerDefendsPoint(Player* player, BG_AV_Nodes node)
{
    MANGOS_ASSERT(GetStatus() == STATUS_IN_PROGRESS);

    PvpTeamIndex teamIdx = GetTeamIndexByTeamId(player->GetTeam());

    if (m_Nodes[node].Owner == BattleGroundAVTeamIndex(teamIdx) || m_Nodes[node].State != POINT_ASSAULTED)
    {
        return;
    }
    if (m_Nodes[node].TotalOwner == BG_AV_TEAM_NEUTRAL)     // initial snowfall capture
    {
        // until snowfall doesn't belong to anyone it is better handled in assault - code (best would be to have a special function
        // for neutral nodes.. but doing this just for snowfall will be a bit to much i think
        MANGOS_ASSERT(node == BG_AV_NODES_SNOWFALL_GRAVE);  // currently the only neutral grave
        EventPlayerAssaultsPoint(player, node);
        return;
    }

    DEBUG_LOG("BattleGroundAV: player defends node: %i", node);
    if (m_Nodes[node].PrevOwner != BattleGroundAVTeamIndex(teamIdx))
    {
        sLog.outError("BattleGroundAV: player defends point which doesn't belong to his team %i", node);
        return;
    }

    DefendNode(node, teamIdx);                              // set the right variables for nodeinfo
    PopulateNode(node);                                     // spawn node-creatures (defender for example)
    UpdateNodeWorldState(node);                             // send new mapicon to the player

    if (IsTower(node))
    {
        SendYell2ToAll(LANG_BG_AV_TOWER_DEFENDED, LANG_UNIVERSAL, GetSingleCreatureGuid(BG_AV_HERALD, 0),
            GetNodeName(node),
            (teamIdx == TEAM_INDEX_ALLIANCE) ? LANG_BG_ALLY : LANG_BG_HORDE);
        UpdatePlayerScore(player, SCORE_TOWERS_DEFENDED, 1);
        PlaySoundToAll(BG_AV_SOUND_BOTH_TOWER_DEFEND);
    }
    else
    {
        SendYell2ToAll(LANG_BG_AV_GRAVE_DEFENDED, LANG_UNIVERSAL, GetSingleCreatureGuid(BG_AV_HERALD, 0),
            GetNodeName(node),
            (teamIdx == TEAM_INDEX_ALLIANCE) ? LANG_BG_ALLY : LANG_BG_HORDE);
        UpdatePlayerScore(player, SCORE_GRAVEYARDS_DEFENDED, 1);
        // update the statistic for the defending player
        PlaySoundToAll((teamIdx == TEAM_INDEX_ALLIANCE) ? BG_AV_SOUND_ALLIANCE_GOOD : BG_AV_SOUND_HORDE_GOOD);
    }
}

/**
 * @brief Handles when a player assaults a point in Alterac Valley.
 *
 * Processes the assault of towers and graveyards, updating node ownership from enemy control
 * to a contested state. Sends announcements, updates player scores, and plays appropriate sounds.
 *
 * @param player Pointer to the player assaulting the point.
 * @param node The node index being assaulted.
 */
void BattleGroundAV::EventPlayerAssaultsPoint(Player* player, BG_AV_Nodes node)
{
    PvpTeamIndex teamIdx  = GetTeamIndexByTeamId(player->GetTeam());
    DEBUG_LOG("BattleGroundAV: player assaults node %i", node);
    if (m_Nodes[node].Owner == BattleGroundAVTeamIndex(teamIdx) || BattleGroundAVTeamIndex(teamIdx) == m_Nodes[node].TotalOwner)
    {
        return;
    }

    AssaultNode(node, teamIdx);                             // update nodeinfo variables
    UpdateNodeWorldState(node);                             // send mapicon
    PopulateNode(node);

    if (IsTower(node))
    {
        SendYell2ToAll(LANG_BG_AV_TOWER_ASSAULTED, LANG_UNIVERSAL, GetSingleCreatureGuid(BG_AV_HERALD, 0),
            GetNodeName(node),
            (teamIdx == TEAM_INDEX_ALLIANCE) ? LANG_BG_ALLY : LANG_BG_HORDE);
        UpdatePlayerScore(player, SCORE_TOWERS_ASSAULTED, 1);
    }
    else
    {
        SendYell2ToAll(LANG_BG_AV_GRAVE_ASSAULTED, LANG_UNIVERSAL, GetSingleCreatureGuid(BG_AV_HERALD, 0),
            GetNodeName(node),
            (teamIdx == TEAM_INDEX_ALLIANCE) ? LANG_BG_ALLY : LANG_BG_HORDE);
        // update the statistic for the assaulting player
        UpdatePlayerScore(player, SCORE_GRAVEYARDS_ASSAULTED, 1);
    }

    PlaySoundToAll((teamIdx == TEAM_INDEX_ALLIANCE) ? BG_AV_SOUND_ALLIANCE_ASSAULTS : BG_AV_SOUND_HORDE_ASSAULTS);
}

/**
 * @brief Fills initial world state values for Alterac Valley.
 *
 * Sends all node state information to clients when they enter the battleground,
 * including node ownership, captured towers, and graveyard status.
 *
 * @param data The packet to write world state data to.
 * @param count Reference to the count of world state entries.
 */
void BattleGroundAV::FillInitialWorldStates(WorldPacket& data, uint32& count)
{
    bool stateok;
    for (uint8 i = BG_AV_NODES_FIRSTAID_STATION; i < BG_AV_NODES_MAX; ++i)
    {
        for (uint8 j = 0; j < BG_AV_MAX_STATES; ++j)
        {
            stateok = (m_Nodes[i].State == j);
            FillInitialWorldState(data, count, BG_AV_NodeWorldStates[i][GetWorldStateType(j, BG_AV_TEAM_ALLIANCE)],
                m_Nodes[i].Owner == BG_AV_TEAM_ALLIANCE && stateok);
            FillInitialWorldState(data, count, BG_AV_NodeWorldStates[i][GetWorldStateType(j, BG_AV_TEAM_HORDE)],
                m_Nodes[i].Owner == BG_AV_TEAM_HORDE && stateok);
        }
    }

    if (m_Nodes[BG_AV_NODES_SNOWFALL_GRAVE].Owner == BG_AV_TEAM_NEUTRAL)    // cause neutral teams aren't handled generic
    {
        FillInitialWorldState(data, count, AV_SNOWFALL_N, WORLD_STATE_ADD);
    }

    FillInitialWorldState(data, count, BG_AV_Alliance_Score, m_TeamScores[TEAM_INDEX_ALLIANCE]);
    FillInitialWorldState(data, count, BG_AV_Horde_Score,    m_TeamScores[TEAM_INDEX_HORDE]);
    if (GetStatus() == STATUS_IN_PROGRESS)                  // only if game is running the teamscores are displayed
    {
        FillInitialWorldState(data, count, BG_AV_SHOW_A_SCORE, WORLD_STATE_ADD);
        FillInitialWorldState(data, count, BG_AV_SHOW_H_SCORE, WORLD_STATE_ADD);
    }
    else
    {
        FillInitialWorldState(data, count, BG_AV_SHOW_A_SCORE, WORLD_STATE_REMOVE);
        FillInitialWorldState(data, count, BG_AV_SHOW_H_SCORE, WORLD_STATE_REMOVE);
    }

    FillInitialWorldState(data, count, BG_AV_MineWorldStates[BG_AV_NORTH_MINE][m_Mine_Owner[BG_AV_NORTH_MINE]], WORLD_STATE_ADD);
    if (m_Mine_Owner[BG_AV_NORTH_MINE] != m_Mine_PrevOwner[BG_AV_NORTH_MINE])
    {
        FillInitialWorldState(data, count, BG_AV_MineWorldStates[BG_AV_NORTH_MINE][m_Mine_PrevOwner[BG_AV_NORTH_MINE]], WORLD_STATE_REMOVE);
    }

    FillInitialWorldState(data, count, BG_AV_MineWorldStates[BG_AV_SOUTH_MINE][m_Mine_Owner[BG_AV_SOUTH_MINE]], WORLD_STATE_ADD);
    if (m_Mine_Owner[BG_AV_SOUTH_MINE] != m_Mine_PrevOwner[BG_AV_SOUTH_MINE])
    {
        FillInitialWorldState(data, count, BG_AV_MineWorldStates[BG_AV_SOUTH_MINE][m_Mine_PrevOwner[BG_AV_SOUTH_MINE]], WORLD_STATE_REMOVE);
    }
}

/**
 * @brief Updates the displayed world state for a single node.
 *
 * Adds the current node state to the client world state display and removes the
 * previous one, including special handling for the neutral Snowfall graveyard.
 *
 * @param node The node whose world state should be refreshed.
 */
void BattleGroundAV::UpdateNodeWorldState(BG_AV_Nodes node)
{
    UpdateWorldState(BG_AV_NodeWorldStates[node][GetWorldStateType(m_Nodes[node].State, m_Nodes[node].Owner)], WORLD_STATE_ADD);
    if (m_Nodes[node].PrevOwner == BG_AV_TEAM_NEUTRAL)      // currently only snowfall is supported as neutral node
    {
        UpdateWorldState(AV_SNOWFALL_N, WORLD_STATE_REMOVE);
    }
    else
    {
        UpdateWorldState(BG_AV_NodeWorldStates[node][GetWorldStateType(m_Nodes[node].PrevState, m_Nodes[node].PrevOwner)], WORLD_STATE_REMOVE);
    }
}

/**
 * @brief Sends mine ownership world state updates to all clients.
 *
 * Updates the world state to reflect which team currently owns a mine (North or South).
 * Removes the previous owner's world state and adds the new owner's state.
 *
 * @param mine The mine index (BG_AV_NORTH_MINE or BG_AV_SOUTH_MINE).
 */
void BattleGroundAV::SendMineWorldStates(uint32 mine)
{
    MANGOS_ASSERT(mine == BG_AV_NORTH_MINE || mine == BG_AV_SOUTH_MINE);

    UpdateWorldState(BG_AV_MineWorldStates[mine][m_Mine_Owner[mine]], WORLD_STATE_ADD);
    if (m_Mine_Owner[mine] != m_Mine_PrevOwner[mine])
    {
        UpdateWorldState(BG_AV_MineWorldStates[mine][m_Mine_PrevOwner[mine]], WORLD_STATE_REMOVE);
    }
}

/**
 * @brief Finds the closest valid graveyard for a player.
 *
 * Searches all controlled graveyards for the player's team and returns the nearest
 * available location. If no controlled graveyard is available, the team cave spawn
 * is used as a fallback.
 *
 * @param plr The player requesting a graveyard location.
 * @return Pointer to the closest valid graveyard entry.
 */
WorldSafeLocsEntry const* BattleGroundAV::GetClosestGraveYard(Player* plr)
{
    float x = plr->Where().X();
    float y = plr->Where().Y();
    BattleGroundAVTeamIndex teamIdx = GetAVTeamIndexByTeamId(plr->GetTeam());
    WorldSafeLocsEntry const* good_entry = NULL;
    if (GetStatus() == STATUS_IN_PROGRESS)
    {
        // Is there any occupied node for this team?
        float mindist = 9999999.0f;
        for (uint8 i = BG_AV_NODES_FIRSTAID_STATION; i <= BG_AV_NODES_FROSTWOLF_HUT; ++i)
        {
            if (m_Nodes[i].Owner != teamIdx || m_Nodes[i].State != POINT_CONTROLLED)
            {
                continue;
            }
            WorldSafeLocsEntry const* entry = sWorldSafeLocsStore.LookupEntry(BG_AV_GraveyardIds[i]);
            if (!entry)
            {
                continue;
            }
            float dist = (entry->x - x) * (entry->x - x) + (entry->y - y) * (entry->y - y);
            if (mindist > dist)
            {
                mindist = dist;
                good_entry = entry;
            }
        }
    }
    // If not, place ghost in the starting-cave
    if (!good_entry)
    {
        good_entry = sWorldSafeLocsStore.LookupEntry(BG_AV_GraveyardIds[teamIdx + 7]);
    }

    return good_entry;
}

/**
 * @brief Gets the language string ID for a node name.
 *
 * Returns the appropriate language entry for the given node's display name.
 *
 * @param node The node index.
 * @return The language entry ID for the node name.
 */
uint32 BattleGroundAV::GetNodeName(BG_AV_Nodes node) const
{
    switch (node)
    {
        case BG_AV_NODES_FIRSTAID_STATION:  return LANG_BG_AV_NODE_GRAVE_STORM_AID;
        case BG_AV_NODES_DUNBALDAR_SOUTH:   return LANG_BG_AV_NODE_TOWER_DUN_S;
        case BG_AV_NODES_DUNBALDAR_NORTH:   return LANG_BG_AV_NODE_TOWER_DUN_N;
        case BG_AV_NODES_STORMPIKE_GRAVE:   return LANG_BG_AV_NODE_GRAVE_STORMPIKE;
        case BG_AV_NODES_ICEWING_BUNKER:    return LANG_BG_AV_NODE_TOWER_ICEWING;
        case BG_AV_NODES_STONEHEART_GRAVE:  return LANG_BG_AV_NODE_GRAVE_STONE;
        case BG_AV_NODES_STONEHEART_BUNKER: return LANG_BG_AV_NODE_TOWER_STONE;
        case BG_AV_NODES_SNOWFALL_GRAVE:    return LANG_BG_AV_NODE_GRAVE_SNOW;
        case BG_AV_NODES_ICEBLOOD_TOWER:    return LANG_BG_AV_NODE_TOWER_ICE;
        case BG_AV_NODES_ICEBLOOD_GRAVE:    return LANG_BG_AV_NODE_GRAVE_ICE;
        case BG_AV_NODES_TOWER_POINT:       return LANG_BG_AV_NODE_TOWER_POINT;
        case BG_AV_NODES_FROSTWOLF_GRAVE:   return LANG_BG_AV_NODE_GRAVE_FROST;
        case BG_AV_NODES_FROSTWOLF_ETOWER:  return LANG_BG_AV_NODE_TOWER_FROST_E;
        case BG_AV_NODES_FROSTWOLF_WTOWER:  return LANG_BG_AV_NODE_TOWER_FROST_W;
        case BG_AV_NODES_FROSTWOLF_HUT:     return LANG_BG_AV_NODE_GRAVE_FROST_HUT;
        default:
            return 0;
            break;  // TODO: Don't think this is needed as well as return 0; above
    }
}

/**
 * @brief Handles assault of a node in Alterac Valley.
 *
 * Updates node state to reflect ongoing assault. Sets appropriate capture timers based on
 * previous ownership (neutral vs. previously owned).
 *
 * @param node The node index being assaulted.
 * @param teamIdx The team assaulting the node.
 */
void BattleGroundAV::AssaultNode(BG_AV_Nodes node, PvpTeamIndex teamIdx)
{
    MANGOS_ASSERT(m_Nodes[node].TotalOwner != BattleGroundAVTeamIndex(teamIdx));
    MANGOS_ASSERT(m_Nodes[node].Owner != BattleGroundAVTeamIndex(teamIdx));
    // only assault an assaulted node if no totalowner exists:
    MANGOS_ASSERT(m_Nodes[node].State != POINT_ASSAULTED || m_Nodes[node].TotalOwner == BG_AV_TEAM_NEUTRAL);
    // the timer gets another time, if the previous owner was 0 == Neutral
    m_Nodes[node].Timer      = (m_Nodes[node].PrevOwner != BG_AV_TEAM_NEUTRAL) ? BG_AV_CAPTIME : BG_AV_SNOWFALL_FIRSTCAP;
    m_Nodes[node].PrevOwner  = m_Nodes[node].Owner;
    m_Nodes[node].Owner      = BattleGroundAVTeamIndex(teamIdx);
    m_Nodes[node].PrevState  = m_Nodes[node].State;
    m_Nodes[node].State      = POINT_ASSAULTED;
}

/**
 * @brief Destroys a node in Alterac Valley.
 *
 * Removes controlled nodes, despawning associated creatures and objects.
 * Used when a node is captured or contested.
 *
 * @param node The node index to destroy.
 */
void BattleGroundAV::DestroyNode(BG_AV_Nodes node)
{
    MANGOS_ASSERT(m_Nodes[node].State == POINT_ASSAULTED);

    m_Nodes[node].TotalOwner = m_Nodes[node].Owner;
    m_Nodes[node].PrevOwner  = m_Nodes[node].Owner;
    m_Nodes[node].PrevState  = m_Nodes[node].State;
    m_Nodes[node].State      = POINT_CONTROLLED;
    m_Nodes[node].Timer      = 0;
}

/**
 * @brief Initializes a node to its starting ownership and state.
 *
 * Sets the initial owner, previous owner, control state, timer, and active event
 * data for a node when Alterac Valley is reset or created.
 *
 * @param node The node to initialize.
 * @param teamIdx The starting owner of the node.
 * @param tower true if the node is a tower; otherwise, false.
 */
void BattleGroundAV::InitNode(BG_AV_Nodes node, BattleGroundAVTeamIndex teamIdx, bool tower)
{
    m_Nodes[node].TotalOwner = teamIdx;
    m_Nodes[node].Owner      = teamIdx;
    m_Nodes[node].PrevOwner  = teamIdx;
    m_Nodes[node].State      = POINT_CONTROLLED;
    m_Nodes[node].PrevState  = m_Nodes[node].State;
    m_Nodes[node].State      = POINT_CONTROLLED;
    m_Nodes[node].Timer      = 0;
    m_Nodes[node].Tower      = tower;
    m_ActiveEvents[node] = teamIdx * BG_AV_MAX_STATES + m_Nodes[node].State;
    if (IsGrave(node))                                      // grave-creatures are special cause of a quest
    {
        m_ActiveEvents[node + BG_AV_NODES_MAX]  = teamIdx * BG_AV_MAX_GRAVETYPES;
    }
}

/**
 * @brief Defends a node in Alterac Valley.
 *
 * Updates node state when a previously contested node is successfully defended
 * and returns to full team control.
 *
 * @param node The node index being defended.
 * @param teamIdx The team defending the node.
 */
void BattleGroundAV::DefendNode(BG_AV_Nodes node, PvpTeamIndex teamIdx)
{
    MANGOS_ASSERT(m_Nodes[node].TotalOwner == BattleGroundAVTeamIndex(teamIdx));
    MANGOS_ASSERT(m_Nodes[node].Owner != BattleGroundAVTeamIndex(teamIdx));
    MANGOS_ASSERT(m_Nodes[node].State != POINT_CONTROLLED);
    m_Nodes[node].PrevOwner  = m_Nodes[node].Owner;
    m_Nodes[node].Owner      = BattleGroundAVTeamIndex(teamIdx);
    m_Nodes[node].PrevState  = m_Nodes[node].State;
    m_Nodes[node].State      = POINT_CONTROLLED;
    m_Nodes[node].Timer      = 0;
}

/**
 * @brief Resets Alterac Valley to initial state.
 *
 * Resets all node states, mine ownership, team scores, quest status, and reputation/honor
 * values. Accounts for weekend event bonuses when calculating rewards.
 */
void BattleGroundAV::Reset()
{
    BattleGround::Reset();
    // set the reputation and honor variables:
    bool isBGWeekend = BattleGroundMgr::IsBGWeekend(GetTypeID());

    m_HonorMapComplete    = (isBGWeekend) ? BG_AV_KILL_MAP_COMPLETE_HOLIDAY : BG_AV_KILL_MAP_COMPLETE;
    m_RepTowerDestruction = (isBGWeekend) ? BG_AV_REP_TOWER_HOLIDAY         : BG_AV_REP_TOWER;
    m_RepCaptain          = (isBGWeekend) ? BG_AV_REP_CAPTAIN_HOLIDAY       : BG_AV_REP_CAPTAIN;
    m_RepBoss             = (isBGWeekend) ? BG_AV_REP_BOSS_HOLIDAY          : BG_AV_REP_BOSS;
    m_RepOwnedGrave       = (isBGWeekend) ? BG_AV_REP_OWNED_GRAVE_HOLIDAY   : BG_AV_REP_OWNED_GRAVE;
    m_RepSurviveCaptain   = (isBGWeekend) ? BG_AV_REP_SURVIVING_CAPTAIN_HOLIDAY : BG_AV_REP_SURVIVING_CAPTAIN;
    m_RepSurviveTower     = (isBGWeekend) ? BG_AV_REP_SURVIVING_TOWER_HOLIDAY : BG_AV_REP_SURVIVING_TOWER;
    m_RepOwnedMine        = (isBGWeekend) ? BG_AV_REP_OWNED_MINE_HOLIDAY    : BG_AV_REP_OWNED_MINE;

    for (uint8 i = 0; i < PVP_TEAM_COUNT; ++i)
    {
        for (uint8 j = 0; j < BG_AV_MAX_TURNINS; ++j)
        {
            m_Team_QuestStatus[i][j] = 0;
        }
        for (uint8 j = 0; j < BG_AV_MAX_ASSAULTS; ++j)
        {
            m_AssaultCooldown[i][j] = 0;
            m_AssaultUsed[i][j] = false;
        }
        m_CaptainBuffTimer[i]   = urand(BG_AV_BUFF_TIMER_MIN, BG_AV_BUFF_TIMER_MAX);
        m_GeneralBuffTimer[i]   = urand(BG_AV_BUFF_TIMER_MIN, BG_AV_BUFF_TIMER_MAX);
        m_TroopLevel[i]         = BG_AV_TROOPS_BASIC;
        m_TeamScores[i]         = BG_AV_SCORE_INITIAL_POINTS;
        m_ActiveEvents[BG_AV_NodeEventCaptainDead_A + i] = BG_EVENT_NONE;
    }

    for (uint8 i = 0; i < BG_AV_MAX_MINES; ++i)
    {
        m_Mine_Owner[i] = BG_AV_TEAM_NEUTRAL;
        m_Mine_PrevOwner[i] = m_Mine_Owner[i];
        m_ActiveEvents[BG_AV_MINE_BOSSES + i] = BG_AV_TEAM_NEUTRAL;
        m_ActiveEvents[BG_AV_MINE_EVENT + i] = BG_AV_TEAM_NEUTRAL;
        m_Mine_Timer[i] = BG_AV_MINE_TICK_TIMER;
    }

    m_ActiveEvents[BG_AV_CAPTAIN_A] = 0;
    m_ActiveEvents[BG_AV_CAPTAIN_H] = 0;
    m_ActiveEvents[BG_AV_HERALD] = 0;
    m_ActiveEvents[BG_AV_BOSS_A] = 0;
    m_ActiveEvents[BG_AV_BOSS_H] = 0;
    for (BG_AV_Nodes i = BG_AV_NODES_DUNBALDAR_SOUTH; i <= BG_AV_NODES_FROSTWOLF_WTOWER; ++i)  // towers
    {
        m_ActiveEvents[BG_AV_MARSHAL_A_SOUTH + i - BG_AV_NODES_DUNBALDAR_SOUTH] = 0;
    }

    for (BG_AV_Nodes i = BG_AV_NODES_FIRSTAID_STATION; i <= BG_AV_NODES_STONEHEART_GRAVE; ++i)  // alliance graves
    {
        InitNode(i, BG_AV_TEAM_ALLIANCE, false);
    }
    for (BG_AV_Nodes i = BG_AV_NODES_DUNBALDAR_SOUTH; i <= BG_AV_NODES_STONEHEART_BUNKER; ++i)  // alliance towers
    {
        InitNode(i, BG_AV_TEAM_ALLIANCE, true);
    }

    for (BG_AV_Nodes i = BG_AV_NODES_ICEBLOOD_GRAVE; i <= BG_AV_NODES_FROSTWOLF_HUT; ++i)       // horde graves
    {
        InitNode(i, BG_AV_TEAM_HORDE, false);
    }
    for (BG_AV_Nodes i = BG_AV_NODES_ICEBLOOD_TOWER; i <= BG_AV_NODES_FROSTWOLF_WTOWER; ++i)    // horde towers
    {
        InitNode(i, BG_AV_TEAM_HORDE, true);
    }

    InitNode(BG_AV_NODES_SNOWFALL_GRAVE, BG_AV_TEAM_NEUTRAL, false);                            // give snowfall neutral owner
}

/// <summary>
/// Gets the premature finish winning team.
/// </summary>
Team BattleGroundAV::GetPrematureWinner()
{
    int32 hordeScore = m_TeamScores[TEAM_INDEX_HORDE];
    int32 allianceScore = m_TeamScores[TEAM_INDEX_ALLIANCE];

    if (hordeScore > allianceScore)
    {
        return HORDE;
    }
    if (allianceScore > hordeScore)
    {
        return ALLIANCE;
    }

    // If the values are equal, fall back to number of players on each team
    return BattleGround::GetPrematureWinner();
}
