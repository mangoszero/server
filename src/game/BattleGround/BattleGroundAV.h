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
 * @file BattleGroundAV.h
 * @brief Alterac Valley battleground header
 *
 * This header defines the Alterac Valley battleground implementation including:
 * - Tower and graveyard capture mechanics
 * - Boss encounter management
 * - Captain and commander NPC interactions
 * - Resource point generation
 * - Scoring and victory conditions
 * - Multiple objective tracks and dependencies
 *
 * Key features:
 * - Multiple towers and graveyards for each faction
 * - Boss battles determining final outcome
 * - Dynamic NPC armies based on objective control
 * - Resource management and reputation system
 * - Victory condition: First to 1200 points or boss defeat
 *
 * @see BattleGroundAV for implementation
 * @see BattleGround for base class
 */

#ifndef MANGOS_H_BATTLEGROUNDAV
#define MANGOS_H_BATTLEGROUNDAV

#include "Platform/Define.h"
#include "BattleGround.h"

#define BG_AV_MAX_NODE_DISTANCE             25              // distance in which players are still counted in range of a banner (for alliance towers this is calculated from the center of the tower)

#define BG_AV_BOSS_KILL_QUEST_SPELL         23658

#define BG_AV_CAPTIME                       240000          // 4 minutes
#define BG_AV_SNOWFALL_FIRSTCAP             300000          // 5 minutes but i also have seen 4:05

#define BG_AV_SCORE_INITIAL_POINTS          600

// description: KILL = bonushonor kill one kill is 21honor worth at 0
// REP reputation, RES = resources a team will lose
#define BG_AV_KILL_BOSS                     4
#define BG_AV_REP_BOSS                      350
#define BG_AV_REP_BOSS_HOLIDAY              525

#define BG_AV_KILL_CAPTAIN                  3
#define BG_AV_REP_CAPTAIN                   125
#define BG_AV_REP_CAPTAIN_HOLIDAY           185
#define BG_AV_RES_CAPTAIN                   100

#define BG_AV_KILL_TOWER                    3
#define BG_AV_REP_TOWER                     12
#define BG_AV_REP_TOWER_HOLIDAY             18
#define BG_AV_RES_TOWER                     75

#define BG_AV_KILL_GET_COMMANDER            1               // for a safely returned wingcommander

// bonushonor at the end
#define BG_AV_KILL_SURVIVING_TOWER          2
#define BG_AV_REP_SURVIVING_TOWER           12
#define BG_AV_REP_SURVIVING_TOWER_HOLIDAY   18

#define BG_AV_KILL_SURVIVING_CAPTAIN        2
#define BG_AV_REP_SURVIVING_CAPTAIN         125
#define BG_AV_REP_SURVIVING_CAPTAIN_HOLIDAY 175

#define BG_AV_KILL_MAP_COMPLETE             0
#define BG_AV_KILL_MAP_COMPLETE_HOLIDAY     4

#define BG_AV_REP_OWNED_GRAVE               12
#define BG_AV_REP_OWNED_GRAVE_HOLIDAY       18

#define BG_AV_REP_OWNED_MINE                24
#define BG_AV_REP_OWNED_MINE_HOLIDAY        36

/**
 * @brief Enum for various sounds used in the battleground.
 */
enum BG_AV_Sounds
{
    BG_AV_SOUND_NEAR_LOSE               = 8456,             ///< Near loss warning
    BG_AV_SOUND_ALLIANCE_ASSAULTS       = 8212,             ///< Alliance assaults (tower + graveyard + boss)
    BG_AV_SOUND_HORDE_ASSAULTS          = 8174,             ///< Horde assaults (tower + graveyard + boss)
    BG_AV_SOUND_ALLIANCE_GOOD           = 8173,             ///< Alliance good events (wins, captures, defenses)
    BG_AV_SOUND_HORDE_GOOD              = 8213,             ///< Horde good events (wins, captures, defenses)
    BG_AV_SOUND_BOTH_TOWER_DEFEND       = 8192,             ///< Both teams defend towers
    BG_AV_SOUND_ALLIANCE_CAPTAIN        = 8232,             ///< Alliance captain under attack
    BG_AV_SOUND_HORDE_CAPTAIN           = 8333              ///< Horde captain under attack
};

/**
 * @brief Enum for other values used in the battleground.
 */
enum BG_AV_OTHER_VALUES
{
    BG_AV_NORTH_MINE            = 0,        ///< Northern mine
    BG_AV_SOUTH_MINE            = 1,        ///< Southern mine
    BG_AV_MINE_TICK_TIMER       = 45000,    ///< Time between mine ticks
    BG_AV_MINE_RECLAIM_TIMER    = 1200000,  ///< Time to reclaim a mine
    BG_AV_FACTION_A             = 730,      ///< Alliance faction ID
    BG_AV_FACTION_H             = 729       ///< Horde faction ID
};
#define BG_AV_MAX_MINES 2

/**
 * @brief Enum for object IDs used in the battleground.
 */
enum BG_AV_ObjectIds
{
    // mine supplies
    BG_AV_OBJECTID_MINE_N               = 178785,
    BG_AV_OBJECTID_MINE_S               = 178784
};

/**
 * @brief Enum for nodes in the battleground.
 */
enum BG_AV_Nodes
{
    BG_AV_NODES_FIRSTAID_STATION        = 0,
    BG_AV_NODES_STORMPIKE_GRAVE         = 1,
    BG_AV_NODES_STONEHEART_GRAVE        = 2,
    BG_AV_NODES_SNOWFALL_GRAVE          = 3,
    BG_AV_NODES_ICEBLOOD_GRAVE          = 4,
    BG_AV_NODES_FROSTWOLF_GRAVE         = 5,
    BG_AV_NODES_FROSTWOLF_HUT           = 6,
    BG_AV_NODES_DUNBALDAR_SOUTH         = 7,
    BG_AV_NODES_DUNBALDAR_NORTH         = 8,
    BG_AV_NODES_ICEWING_BUNKER          = 9,
    BG_AV_NODES_STONEHEART_BUNKER       = 10,
    BG_AV_NODES_ICEBLOOD_TOWER          = 11,
    BG_AV_NODES_TOWER_POINT             = 12,
    BG_AV_NODES_FROSTWOLF_ETOWER        = 13,
    BG_AV_NODES_FROSTWOLF_WTOWER        = 14,
    BG_AV_NODES_ERROR                   = 255
};
#define BG_AV_NODES_MAX                 15

/**
 * @brief Event constants for Alterac Valley battleground.
 *
 * Used for creature and gameobject event indexing:
 * - Node events use event1=node, event2=BG_AV_States
 * - Event2 values: 0=Alliance assaulted, 1=Alliance control, 2=Horde assaulted, 3=Horde control, 4=Neutral assaulted, 5=Neutral control
 * - Graveyard defenders use event1=BG_AV_NODES_MAX+node (15-21), event2=type
 */
#define BG_AV_MINE_BOSSES            46                    ///< Base event for mine bosses (+ mineid)
#define BG_AV_MINE_BOSSES_NORTH      46                    ///< North mine boss event
#define BG_AV_MINE_BOSSES_SOUTH      47                    ///< South mine boss event
#define BG_AV_CAPTAIN_A              48                    ///< Alliance captain event
#define BG_AV_CAPTAIN_H              49                    ///< Horde captain event
#define BG_AV_MINE_EVENT             50                    ///< Base event for mine events (+ mineid)
#define BG_AV_MINE_EVENT_NORTH       50                    ///< North mine event
#define BG_AV_MINE_EVENT_SOUTH       51                    ///< South mine event

#define BG_AV_MARSHAL_A_SOUTH        52                    ///< Alliance South Marshal
#define BG_AV_MARSHAL_A_NORTH        53                    ///< Alliance North Marshal
#define BG_AV_MARSHAL_A_ICE          54                    ///< Alliance Iceblood Marshal
#define BG_AV_MARSHAL_A_STONE        55                    ///< Alliance Stoneheart Marshal
#define BG_AV_MARSHAL_H_ICE          56                    ///< Horde Iceblood Marshal
#define BG_AV_MARSHAL_H_TOWER        57                    ///< Horde Tower Point Marshal
#define BG_AV_MARSHAL_H_ETOWER       58                    ///< Horde East Tower Marshal
#define BG_AV_MARSHAL_H_WTOWER       59                    ///< Horde West Tower Marshal

#define BG_AV_HERALD                 60                    ///< Herald NPC event
#define BG_AV_BOSS_A                 61                    ///< Alliance Boss event
#define BG_AV_BOSS_H                 62                    ///< Horde Boss event
#define BG_AV_NodeEventCaptainDead_A 63                    ///< Alliance Captain Death event
#define BG_AV_NodeEventCaptainDead_H 64                    ///< Horde Captain Death event

/**
 * @brief Enum for graveyards in the battleground.
 */
enum BG_AV_Graveyards
{
    BG_AV_GRAVE_STORM_AID          = 751,
    BG_AV_GRAVE_STORM_GRAVE        = 689,
    BG_AV_GRAVE_STONE_GRAVE        = 729,
    BG_AV_GRAVE_SNOWFALL           = 169,
    BG_AV_GRAVE_ICE_GRAVE          = 749,
    BG_AV_GRAVE_FROSTWOLF          = 690,
    BG_AV_GRAVE_FROST_HUT          = 750,
    BG_AV_GRAVE_MAIN_ALLIANCE      = 611,
    BG_AV_GRAVE_MAIN_HORDE         = 610
};

const uint32 BG_AV_GraveyardIds[9] = /**< Graveyard IDs array */
{
    BG_AV_GRAVE_STORM_AID,        ///< Stormpike First Aid Station
    BG_AV_GRAVE_STORM_GRAVE,      ///< Stormpike Graveyard
    BG_AV_GRAVE_STONE_GRAVE,      ///< Stoneheart Graveyard
    BG_AV_GRAVE_SNOWFALL,         ///< Snowfall Graveyard
    BG_AV_GRAVE_ICE_GRAVE,        ///< Iceblood Graveyard
    BG_AV_GRAVE_FROSTWOLF,        ///< Frostwolf Graveyard
    BG_AV_GRAVE_FROST_HUT,        ///< Frostwolf Hut
    BG_AV_GRAVE_MAIN_ALLIANCE,    ///< Alliance starting graveyard
    BG_AV_GRAVE_MAIN_HORDE        ///< Horde starting graveyard
};

/**
 * @brief Enum for states of nodes in the battleground.
 */
enum BG_AV_States
{
    POINT_ASSAULTED             = 0,        ///< Node is being assaulted
    POINT_CONTROLLED            = 1         ///< Node is controlled by a team
};
#define BG_AV_MAX_STATES 2

/**
 * @brief Enum for world states in the battleground.
 */
enum BG_AV_WorldStates
{
    BG_AV_Alliance_Score        = 3127,     ///< Alliance score
    BG_AV_Horde_Score           = 3128,     ///< Horde score
    BG_AV_SHOW_H_SCORE          = 3133,     ///< Show Horde score
    BG_AV_SHOW_A_SCORE          = 3134,     ///< Show Alliance score
    AV_SNOWFALL_N               = 1966      ///< Snowfall node
};

/**
 * @brief Special version with more wide values range than BattleGroundTeamIndex.
 *
 * BattleGroundAVTeamIndex <- BattleGroundTeamIndex cast safe
 * BattleGroundAVTeamIndex -> BattleGroundTeamIndex cast safe and array with BG_TEAMS_COUNT elements must checked != BG_AV_TEAM_NEUTRAL before used
 *
 */
enum BattleGroundAVTeamIndex
{
    BG_AV_TEAM_ALLIANCE        = TEAM_INDEX_ALLIANCE,    ///< Alliance team index
    BG_AV_TEAM_HORDE           = TEAM_INDEX_HORDE,       ///< Horde team index
    BG_AV_TEAM_NEUTRAL         = TEAM_INDEX_NEUTRAL,     ///< Neutral team (snowfall owner)
};

#define BG_AV_TEAMS_COUNT 3

const uint32 BG_AV_MineWorldStates[2][BG_AV_TEAMS_COUNT] = /**< alliance_control horde_control neutral_control */
{
    {1358, 1359, 1360},    ///< North mine world states
    {1355, 1356, 1357}     ///< South mine world states
};

const uint32 BG_AV_NodeWorldStates[BG_AV_NODES_MAX][4] = /**< alliance_assault alliance_control h_assault h_control (index: team * BG_AV_MAX_STATES + state) */
{
    // Stormpike first aid station
    {1326, 1325, 1328, 1327},    ///< Alliance assault, control, Horde assault, control
    // Stormpike Graveyard
    {1335, 1333, 1336, 1334},    ///< Alliance assault, control, Horde assault, control
    // Stoneheart Grave
    {1304, 1302, 1303, 1301},    ///< Alliance assault, control, Horde assault, control
    // Snowfall Grave
    {1343, 1341, 1344, 1342},    ///< Alliance assault, control, Horde assault, control
    // Iceblood grave
    {1348, 1346, 1349, 1347},    ///< Alliance assault, control, Horde assault, control
    // Frostwolf Grave
    {1339, 1337, 1340, 1338},    ///< Alliance assault, control, Horde assault, control
    // Frostwolf Hut
    {1331, 1329, 1332, 1330},    ///< Alliance assault, control, Horde assault, control
    // Dunbaldar South Bunker
    {1375, 1361, 1378, 1370},    ///< Alliance assault, control, Horde assault, control
    // Dunbaldar North Bunker
    {1374, 1362, 1379, 1371},    ///< Alliance assault, control, Horde assault, control
    // Icewing Bunker
    {1376, 1363, 1380, 1372},    ///< Alliance assault, control, Horde assault, control
    // Stoneheart Bunker
    {1377, 1364, 1381, 1373},    ///< Alliance assault, control, Horde assault, control
    // Iceblood Tower
    {1390, 1368, 1395, 1385},    ///< Alliance assault, control, Horde assault, control
    // Tower Point
    {1389, 1367, 1394, 1384},    ///< Alliance assault, control, Horde assault, control
    // Frostwolf East
    {1388, 1366, 1393, 1383},    ///< Alliance assault, control, Horde assault, control
    // Frostwolf West
    {1387, 1365, 1392, 1382},    ///< Alliance assault, control, Horde assault, control
};

#define BG_AV_MAX_GRAVETYPES 4

/**
 * @brief Through the armor scrap quest, 4 different grave defenders exist.
 *
 * Graveyard defenders can be in 4 different states through armor scrap quests.
 */
enum BG_AV_QuestIds
{
    BG_AV_QUEST_A_SCRAPS1       = 7223,                     ///< Alliance scrap quest 1
    BG_AV_QUEST_A_SCRAPS2       = 6781,                     ///< Alliance scrap quest 2
    BG_AV_QUEST_H_SCRAPS1       = 7224,                     ///< Horde scrap quest 1
    BG_AV_QUEST_H_SCRAPS2       = 6741,                     ///< Horde scrap quest 2
    BG_AV_QUEST_A_COMMANDER1    = 6942,                     ///< Alliance commander quest 1
    BG_AV_QUEST_H_COMMANDER1    = 6825,                     ///< Horde commander quest 1
    BG_AV_QUEST_A_COMMANDER2    = 6941,                     ///< Alliance commander quest 2
    BG_AV_QUEST_H_COMMANDER2    = 6826,                     ///< Horde commander quest 2
    BG_AV_QUEST_A_COMMANDER3    = 6943,                     ///< Alliance commander quest 3
    BG_AV_QUEST_H_COMMANDER3    = 6827,                     ///< Horde commander quest 3
    BG_AV_QUEST_A_BOSS1         = 7386,                     ///< Alliance boss quest 1
    BG_AV_QUEST_H_BOSS1         = 7385,                     ///< Horde boss quest 1
    BG_AV_QUEST_A_BOSS2         = 6881,                     ///< Alliance boss quest 2
    BG_AV_QUEST_H_BOSS2         = 6801,                     ///< Horde boss quest 2
    BG_AV_QUEST_A_NEAR_MINE     = 5892,                     ///< Alliance near mine quest
    BG_AV_QUEST_H_NEAR_MINE     = 5893,                     ///< Horde near mine quest
    BG_AV_QUEST_A_OTHER_MINE    = 6982,                     ///< Alliance other mine quest
    BG_AV_QUEST_H_OTHER_MINE    = 6985,                     ///< Horde other mine quest
    BG_AV_QUEST_A_RIDER_HIDE    = 7026,                     ///< Alliance rider hide quest
    BG_AV_QUEST_H_RIDER_HIDE    = 7002,                     ///< Horde rider hide quest
    BG_AV_QUEST_A_RIDER_TAME    = 7027,                     ///< Alliance rider tame quest
    BG_AV_QUEST_H_RIDER_TAME    = 7001,                     ///< Horde rider tame quest
    BG_AV_QUEST_A_GRAVEYARD     = 7081,                     ///< Alterac Valley Graveyards (Alliance)
    BG_AV_QUEST_H_GRAVEYARD     = 7082,                     ///< The Graveyards of Alterac (Horde)
    BG_AV_QUEST_A_TOWER         = 7102,                     ///< Towers and Bunkers (Alliance)
    BG_AV_QUEST_H_TOWER         = 7101,                     ///< Towers and Bunkers (Horde)
    BG_AV_QUEST_A_MINE          = 7122,                     ///< Capture a Mine (Alliance)
    BG_AV_QUEST_H_MINE          = 7124                      ///< Capture a Mine (Horde)
};

/**
 * @brief The turn-ins each team counts, through the repeatable quests.
 *
 * The scraps count 20 a turn-in; the others count the quests turned in,
 * the boss quest that takes five items counting five.
 */
enum BG_AV_TurnIns
{
    BG_AV_TURNIN_SCRAPS             = 0,    ///< Armor scraps: the smith can upgrade the troops at 500, 1000, 1500
    BG_AV_TURNIN_AIR_SOLDIER        = 1,    ///< Soldier's flesh or medal (Guse, Slidore)
    BG_AV_TURNIN_AIR_LIEUTENANT     = 2,    ///< Lieutenant's flesh or medal (Jeztor, Vipore)
    BG_AV_TURNIN_AIR_COMMANDER      = 3,    ///< Commander's flesh or medal (Mulverick, Ichman)
    BG_AV_TURNIN_WORLD_BOSS         = 4,    ///< Soldier's blood or storm crystals
    BG_AV_TURNIN_NEAR_MINE          = 5,    ///< Supplies from the mine on the team's side
    BG_AV_TURNIN_FAR_MINE           = 6,    ///< Supplies from the mine on the enemy's side
    BG_AV_TURNIN_HIDES              = 7,    ///< Hides of the enemy's mounts
    BG_AV_TURNIN_TAMED              = 8,    ///< Mounts tamed for the stables
    BG_AV_MAX_TURNINS               = 9
};

/**
 * @brief The side assaults the turn-ins prepare.
 *
 * Each Wing Commander's turn-ins either give a beacon, which calls his riders
 * where it is planted, or, once a game, send the commander himself to strike
 * the enemy's base. Launching an assault spends the turn-ins that made it
 * ready; the scripts of the NPCs make it happen.
 */
enum BG_AV_Assaults
{
    BG_AV_ASSAULT_BEACON_SOLDIER    = 0,    ///< Guse's or Slidore's beacon
    BG_AV_ASSAULT_BEACON_LIEUTENANT = 1,    ///< Jeztor's or Vipore's beacon
    BG_AV_ASSAULT_BEACON_COMMANDER  = 2,    ///< Mulverick's or Ichman's beacon
    BG_AV_ASSAULT_FLEET_SOLDIER     = 3,    ///< Guse or Slidore takes to the air
    BG_AV_ASSAULT_FLEET_LIEUTENANT  = 4,    ///< Jeztor or Vipore takes to the air
    BG_AV_ASSAULT_FLEET_COMMANDER   = 5,    ///< Mulverick or Ichman takes to the air
    BG_AV_ASSAULT_CAVALRY           = 6,    ///< The wolf or ram riders charge
    BG_AV_ASSAULT_GROUND            = 7,    ///< The reavers or commandos march
    BG_AV_ASSAULT_WORLD_BOSS        = 8,    ///< Lokholar or Ivus is summoned
    BG_AV_MAX_ASSAULTS              = 9
};

#define BG_AV_ASSAULT_COOLDOWN      (30 * MINUTE * IN_MILLISECONDS)

/**
 * @brief The level of a team's troops. Once the armor scraps are in, a
 * player of honored standing tells the smith to upgrade them.
 */
enum BG_AV_TroopLevels
{
    BG_AV_TROOPS_BASIC              = 0,
    BG_AV_TROOPS_SEASONED           = 1,
    BG_AV_TROOPS_VETERAN            = 2,
    BG_AV_TROOPS_CHAMPION           = 3
};

/**
 * @brief The periodic buffs of patch 1.11: the Captain's 20% hit points, and
 * the General's Warcry once the troops are upgraded.
 */
enum BG_AV_BuffSpells
{
    BG_AV_SPELL_FURY_OF_THE_FROSTWOLF   = 22751,    ///< Captain Galvangar
    BG_AV_SPELL_STORMPIKES_SALVATION    = 23693,    ///< Captain Balinda Stonehearth
    BG_AV_SPELL_GENERALS_WARCRY_1       = 28418,    ///< Seasoned troops: 10% damage
    BG_AV_SPELL_GENERALS_WARCRY_2       = 28419,    ///< Veteran troops: 20% damage
    BG_AV_SPELL_GENERALS_WARCRY_3       = 28420     ///< Champion troops: 30% damage
};

/// The Captain and the General cast their buff every 2 to 6 minutes.
#define BG_AV_BUFF_TIMER_MIN        (2 * MINUTE * IN_MILLISECONDS)
#define BG_AV_BUFF_TIMER_MAX        (6 * MINUTE * IN_MILLISECONDS)

/**
 * @brief Structure to hold information about a node in the battleground.
 */
struct BG_AV_NodeInfo
{
    BattleGroundAVTeamIndex TotalOwner; ///< The total owner of the node
    BattleGroundAVTeamIndex Owner;      ///< The current owner of the node
    BattleGroundAVTeamIndex PrevOwner;  ///< The previous owner of the node
    BG_AV_States State;                 ///< The current state of the node
    BG_AV_States PrevState;             ///< The previous state of the node
    uint32       Timer;                 ///< The timer for the node
    bool         Tower;                 ///< Whether the node is a tower
};

/**
 * @brief Increment operator for BG_AV_Nodes enum.
 *
 * @param i The node to increment.
 * @return BG_AV_Nodes& The incremented node.
 */
inline BG_AV_Nodes& operator++(BG_AV_Nodes& i)
{
    return i = BG_AV_Nodes(i + 1);
}

/**
 * Extends BattleGroundScore with AV-specific attributes:
 * - Graveyard assaults/defenses
 * - Tower assaults/defenses
 * - Complex multi-objective scoring
 */
class BattleGroundAVScore : public BattleGroundScore
{
    public:
        /**
         * @brief Constructor for BattleGroundAVScore.
         */
        BattleGroundAVScore() : GraveyardsAssaulted(0), GraveyardsDefended(0), TowersAssaulted(0), TowersDefended(0), SecondaryObjectives(0), LieutnantCount(0), SecondaryNPC(0) {};

        /**
         * @brief Destructor for BattleGroundAVScore.
         */
        virtual ~BattleGroundAVScore() {};

        // Accessors for AV-specific attributes
        uint32 GetAttr1() const { return GraveyardsAssaulted; }  ///< Number of assaulted graveyards
        uint32 GetAttr2() const { return GraveyardsDefended; }   ///< Number of defended graveyards
        uint32 GetAttr3() const { return TowersAssaulted; }      ///< Number of assaulted towers
        uint32 GetAttr4() const { return TowersDefended; }       ///< Number of defended towers
        uint32 GetAttr5() const { return SecondaryObjectives; }  ///< Number of secondary objectives completed

        uint32 GraveyardsAssaulted; /**< Number of graveyards assaulted. */
        uint32 GraveyardsDefended; /**< Number of graveyards defended. */
        uint32 TowersAssaulted; /**< Number of towers assaulted. */
        uint32 TowersDefended; /**< Number of towers defended. */
        uint32 SecondaryObjectives; /**< Number of secondary objectives completed. */
        uint32 LieutnantCount; /**< Number of lieutenants killed. */
        uint32 SecondaryNPC; /**< Number of secondary NPCs killed. */
};

/**
 * @brief Class for the Alterac Valley battleground.
 *
 * Extends BattleGround with AV-specific mechanics:
 * - Large 40v40 battlefield with multiple objectives
 * - Captain NPCs and boss encounters
 * - Tower capture and reinforcement system
 * - Graveyard control and spirit healers
 * - Resource generation and scoring
 * - Complex multi-objective tracking
 *
 * @see BattleGround for base class
 * @see BattleGroundAVScore for scoring
 */
class BattleGroundAV : public BattleGround
{
    friend class BattleGroundMgr;

    public:
        /**
         * @brief Constructor for BattleGroundAV.
         */
        BattleGroundAV();

        /**
         * @brief Updates the battleground.
         *
         * @param diff The time difference since the last update.
         */
        void Update(uint32 diff) override;

        /**
         * @brief Adds a player to the battleground.
         *
         * @param plr The player to add.
         */
        void AddPlayer(Player* plr) override;

        /**
         * @brief Opens the doors at the start of the battleground.
         */
        void StartingEventOpenDoors() override;

        /**
         * @brief Fills the initial world states for the battleground.
         *
         * @param data The world packet to fill.
         * @param count The count of world states.
         */
        void FillInitialWorldStates(WorldPacket& data, uint32& count) override;

        /**
         * @brief Handles an area trigger.
         *
         * @param source The player who triggered the area.
         * @param trigger The ID of the trigger.
         * @return true If the trigger was handled.
         */
        bool HandleAreaTrigger(Player* source, uint32 trigger) override;

        /**
         * @brief Resets the battleground to its initial state.
         */
        void Reset() override;

        /* General functions */

        /**
         * @brief Updates the score for a team.
         *
         * @param teamIdx The index of the team.
         * @param points The points to add to the team's score.
         */
        void UpdateScore(PvpTeamIndex teamIdx, int32 points);

        /**
         * @brief Updates the score for a player.
         *
         * @param source The player whose score is being updated.
         * @param type The type of score to update.
         * @param value The value to add to the score.
         */
        void UpdatePlayerScore(Player* source, uint32 type, uint32 value) override;

        /* Event handling functions - these are are called from external scripts */

        /**
         * @brief Handles a player clicking on a flag.
         *
         * @param source The player who clicked on the flag.
         * @param target_obj The game object representing the flag.
         */
        void EventPlayerClickedOnFlag(Player* source, GameObject* target_obj) override;

        /**
         * @brief Handles a player being killed.
         *
         * @param player The player who was killed.
         * @param killer The player who killed the player.
         */
        void HandleKillPlayer(Player* player, Player* killer) override;

        /**
         * @brief Handles a unit being killed.
         *
         * @param creature The unit that was killed.
         * @param killer The player who killed the unit.
         */
        void HandleKillUnit(Creature* creature, Player* killer) override;

        /**
         * @brief Handles a quest being completed.
         *
         * @param questid The ID of the quest.
         * @param player The player who completed the quest.
         */
        void HandleQuestComplete(uint32 questid, Player* player);

        /**
         * @brief Checks if a player can do a mine quest.
         *
         * @param GOId The ID of the game object.
         * @param team The team of the player.
         * @return true If the player can do the mine quest.
         */
        bool PlayerCanDoMineQuest(int32 GOId, Team team);

        /* Side assaults, for the scripts of the NPCs that run them */

        /**
         * @brief Gets how far a team has come towards an assault.
         *
         * @param team The team.
         * @param turnIn The turn-in counter.
         * @return uint32 The turn-ins counted since the last assault it
         * prepared.
         */
        uint32 GetTurnInCount(Team team, BG_AV_TurnIns turnIn) const;

        /**
         * @brief Gets how many turn-ins make an assault ready.
         *
         * @param turnIn The turn-in counter.
         * @return uint32 The goal, or 0 for the armor scraps, which raise
         * the troop level instead.
         */
        static uint32 GetTurnInGoal(BG_AV_TurnIns turnIn);

        /**
         * @brief Gets the reputation with the team's faction that a player
         * needs to order an assault (patch 1.6.0 for the air and cavalry).
         *
         * @param assault The assault.
         * @return ReputationRank The lowest rank that may order it.
         */
        static ReputationRank GetAssaultReputation(BG_AV_Assaults assault);

        /**
         * @brief Checks if a team can launch an assault now: its turn-ins
         * are done, it is off cooldown and, if once a game, not yet used.
         *
         * @param team The team.
         * @param assault The assault.
         * @return true If the assault can be launched.
         */
        bool IsAssaultReady(Team team, BG_AV_Assaults assault) const;

        /**
         * @brief Launches an assault: spends the turn-ins that made it
         * ready, then starts its cooldown or uses it up for the game.
         *
         * @param team The team.
         * @param assault The assault.
         * @return true If the assault was ready and is now launched.
         */
        bool LaunchAssault(Team team, BG_AV_Assaults assault);

        /**
         * @brief Gets the level of a team's troops.
         *
         * @param team The team.
         * @return BG_AV_TroopLevels The level the troops were upgraded to.
         */
        BG_AV_TroopLevels GetTroopLevel(Team team) const;

        /**
         * @brief Gets how many armor scraps a team needs in all to upgrade
         * its troops to a level.
         *
         * @param level The level.
         * @return uint32 The armor scraps: 500, 1000 or 1500.
         */
        static uint32 GetTroopUpgradeScraps(BG_AV_TroopLevels level);

        /**
         * @brief Checks if a team has the armor scraps for its next upgrade.
         *
         * @param team The team.
         * @return true If the troops can be upgraded.
         */
        bool CanUpgradeTroops(Team team) const;

        /**
         * @brief Upgrades a team's troops to the next level: the graveyard
         * defenders and the General's Warcry grow with them.
         *
         * @param team The team.
         * @return true If the troops were upgraded.
         */
        bool UpgradeTroops(Team team);

        /**
         * @brief Rewards a team for bringing a Wing Commander home safely.
         *
         * @param team The team the commander belongs to.
         */
        void HandleWingCommanderRescued(Team team);

        /**
         * @brief Ends the battleground.
         *
         * @param winner The team that won the battleground.
         */
        void EndBattleGround(Team winner) override;

        /**
         * @brief Gets the closest graveyard to a player.
         *
         * @param plr The player.
         * @return const WorldSafeLocsEntry* The closest graveyard.
         */
        WorldSafeLocsEntry const* GetClosestGraveYard(Player* plr) override;

        /**
         * @brief Gets the premature winner of the battleground.
         *
         * @return Team The premature winner.
         */
        Team GetPrematureWinner() override;

        /**
         * @brief Gets the AV team index by team ID.
         *
         * @param team The team ID.
         * @return BattleGroundAVTeamIndex The AV team index.
         */
        static BattleGroundAVTeamIndex GetAVTeamIndexByTeamId(Team team) { return BattleGroundAVTeamIndex(GetTeamIndexByTeamId(team)); }

    private:
        /* Node handling functions */

        /**
         * @brief Handles a player assaulting a point.
         *
         * @param player The player assaulting the point.
         * @param node The node being assaulted.
         */
        void EventPlayerAssaultsPoint(Player* player, BG_AV_Nodes node);

        /**
         * @brief Handles a player defending a point.
         *
         * @param player The player defending the point.
         * @param node The node being defended.
         */
        void EventPlayerDefendsPoint(Player* player, BG_AV_Nodes node);

        /**
         * @brief Handles a player destroying a point.
         *
         * @param node The node being destroyed.
         */
        void EventPlayerDestroyedPoint(BG_AV_Nodes node);

        /**
         * @brief Assaults a node.
         *
         * @param node The node being assaulted.
         * @param teamIdx The index of the team assaulting the node.
         */
        void AssaultNode(BG_AV_Nodes node, PvpTeamIndex teamIdx);

        /**
         * @brief Destroys a node.
         *
         * @param node The node being destroyed.
         */
        void DestroyNode(BG_AV_Nodes node);

        /**
         * @brief Initializes a node.
         *
         * @param node The node being initialized.
         * @param teamIdx The index of the team owning the node.
         * @param tower Whether the node is a tower.
         */
        void InitNode(BG_AV_Nodes node, BattleGroundAVTeamIndex teamIdx, bool tower);

        /**
         * @brief Defends a node.
         *
         * @param node The node being defended.
         * @param teamIdx The index of the team defending the node.
         */
        void DefendNode(BG_AV_Nodes node, PvpTeamIndex teamIdx);

        /**
         * @brief Populates a node with NPCs.
         *
         * @param node The node being populated.
         */
        void PopulateNode(BG_AV_Nodes node);

        /**
         * @brief Gets the name of a node.
         *
         * @param node The node.
         * @return uint32 The name of the node.
         */
        uint32 GetNodeName(BG_AV_Nodes node) const;

        /**
         * @brief Checks if a node is a tower.
         *
         * @param node The node.
         * @return bool True if the node is a tower.
         */
        bool IsTower(BG_AV_Nodes node) const { return (node == BG_AV_NODES_ERROR) ? false : m_Nodes[node].Tower; }

        /**
         * @brief Checks if a node is a graveyard.
         *
         * @param node The node.
         * @return bool True if the node is a graveyard.
         */
        bool IsGrave(BG_AV_Nodes node) const { return (node == BG_AV_NODES_ERROR) ? false : !m_Nodes[node].Tower; }

        /* Mine handling functions */

        /**
         * @brief Changes the owner of a mine.
         *
         * @param mine The mine.
         * @param teamIdx The index of the team owning the mine.
         */
        void ChangeMineOwner(uint8 mine, BattleGroundAVTeamIndex teamIdx);

        /**
         * @brief Gives every player in the battleground who has the quest
         * (and has not completed it) the credit for its objectives.
         *
         * @param questId The quest.
         */
        void CompleteQuestForAll(uint32 questId);

        /* World state handling functions */

        /**
         * @brief Gets the world state type for a node.
         *
         * @param state The state of the node.
         * @param teamIdx The index of the team owning the node.
         * @return uint8 The world state type.
         */
        uint8 GetWorldStateType(uint8 state, BattleGroundAVTeamIndex teamIdx) const { return teamIdx * BG_AV_MAX_STATES + state; }

        /**
         * @brief Sends the world states for a mine.
         *
         * @param mine The mine.
         */
        void SendMineWorldStates(uint32 mine);

        /**
         * @brief Updates the world state for a node.
         *
         * @param node The node.
         */
        void UpdateNodeWorldState(BG_AV_Nodes node);

        /* Buff handling functions */

        /**
         * @brief Casts the General's Warcry of the team's troop level on the
         * team, removing the lower ranks so that they never stack.
         *
         * @param team The team.
         */
        void CastGeneralsWarcry(Team team);

        /**
         * @brief Casts the periodic buffs of the Captains and the Generals.
         *
         * @param diff The time since the last update, in milliseconds.
         */
        void UpdateBuffs(uint32 diff);

        /**
         * @brief Loads the grids of the two Captains for the rest of the
         * battle, so that they can yell their buffs (see UpdateBuffs()).
         */
        void LoadCaptainGrids();

        /* Variables */
        uint32 m_Team_QuestStatus[PVP_TEAM_COUNT][BG_AV_MAX_TURNINS];   /**< Turn-ins of each team, by BG_AV_TurnIns. */

        uint32 m_AssaultCooldown[PVP_TEAM_COUNT][BG_AV_MAX_ASSAULTS];   /**< Time left before each assault can be launched again. */
        bool m_AssaultUsed[PVP_TEAM_COUNT][BG_AV_MAX_ASSAULTS];         /**< The once-a-game assaults that were launched. */
        uint32 m_CaptainBuffTimer[PVP_TEAM_COUNT];                      /**< Time until each Captain's next buff. */
        uint32 m_GeneralBuffTimer[PVP_TEAM_COUNT];                      /**< Time until each General's next Warcry. */
        BG_AV_TroopLevels m_TroopLevel[PVP_TEAM_COUNT];                 /**< The level of each team's troops. */

        BG_AV_NodeInfo m_Nodes[BG_AV_NODES_MAX]; /**< Information about each node. */

        // Only for world states needed
        BattleGroundAVTeamIndex m_Mine_Owner[BG_AV_MAX_MINES]; /**< The owner of each mine. */
        BattleGroundAVTeamIndex m_Mine_PrevOwner[BG_AV_MAX_MINES]; /**< The previous owner of each mine. */
        int32 m_Mine_Timer[BG_AV_MAX_MINES]; /**< The timer for each mine. */
        uint32 m_Mine_Reclaim_Timer[BG_AV_MAX_MINES]; /**< The reclaim timer for each mine. */

        uint32 m_HonorMapComplete; /**< The honor for completing the map. */
        uint32 m_RepTowerDestruction; /**< The reputation for destroying a tower. */
        uint32 m_RepCaptain; /**< The reputation for killing a captain. */
        uint32 m_RepBoss; /**< The reputation for killing a boss. */
        uint32 m_RepOwnedGrave; /**< The reputation for owning a graveyard. */
        uint32 m_RepOwnedMine; /**< The reputation for owning a mine. */
        uint32 m_RepSurviveCaptain; /**< The reputation for surviving a captain. */
        uint32 m_RepSurviveTower; /**< The reputation for surviving a tower. */
};

#endif
