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
 * @file Map.cpp
 * @brief Implementation of game world map system
 *
 * This file implements the Map class which manages individual game maps
 * (continents, instances, battlegrounds). Key responsibilities include:
 * - Grid-based map data loading and management
 * - Game object and creature spawning
 * - Player movement and visibility
 * - Instance data management
 * - Transport systems (boats, zeppelins)
 * - Weather systems
 * - Script execution
 *
 * Maps are divided into grids (64x64) that can be loaded/unloaded dynamically
 * to manage memory usage. Each map instance handles its own lifecycle,
 * including loading terrain data, spawning objects, and cleanup.
 */

#include <cmath>
#include "Utilities/Errors.h"
#include <algorithm>
#include <vector>
#include <set>
#include "Utilities/MathDefines.h"
#include "Map.h"
#include "InitialWorldEntry.h"
#include "GameObjectModel.h"
#include "MapManager.h"
#include "Player.h"
#include "GridNotifiers.h"
#include "Log.h"
#include "CellImpl.h"
#include "InstanceData.h"
#include "GridNotifiersImpl.h"
#include "Transports.h"
#include "TransportMap.h"
#include "PlayerRegistry.h"
#include "CorpseManager.h"
#include "ObjectMgr.h"
#include "World.h"
#include "Group.h"
#include "MapRefManager.h"
#include "DBCEnums.h"
#include "MapPersistentStateMgr.h"
#include "MoveMap.h"
#include "Chat.h"
#include "Weather.h"
#include "Transports.h"
#include "ObjectGridLoader.h"
#include "LivingWorldCellEnvelope.h"
#include "Corpse.h"

#ifdef ENABLE_ELUNA
#include "LuaEngine.h"
#include "ElunaConfig.h"
#include "ElunaLoader.h"
#endif /* ENABLE_ELUNA */

/**
 * @brief Map destructor
 *
 * Cleans up all resources associated with the map:
 * - Triggers Eluna OnDestroy callback if enabled
 * - Unloads all grids and objects
 * - Cleans up scheduled scripts
 * - Releases persistent state reference
 * - Deletes instance data
 * - Removes all transports
 * - Unloads MMAP navigation data
 * - Releases terrain data reference
 * - Deletes weather system
 *
 * @note This is called when an instance is unloaded or server shuts down
 */
Map::~Map()
{
#ifdef ENABLE_ELUNA
    if (Eluna* e = GetEluna())
    {
        e->OnDestroy(this);
    }

    if (Eluna* e = GetEluna())
    {
        if (Instanceable())
        {
            e->FreeInstanceId(GetInstanceId());
        }
    }

    delete eluna;
    eluna = nullptr;
#endif /* ENABLE_ELUNA */

    UnloadAll(true);

    if (!m_scriptSchedule.empty())
    {
        sScriptMgr.DecreaseScheduledScriptCount(m_scriptSchedule.size());
    }

    if (m_persistentState)
    {
        m_persistentState->SetUsedByMapState(NULL);          // field pointer can be deleted after this
    }

    delete i_data;
    i_data = NULL;

    // unload instance specific navigation data
    MMAP::MMapFactory::createOrGetMMapManager()->unloadMapInstance(m_TerrainData->GetMapId(), GetInstanceId());

    // release reference count
    if (m_TerrainData->Release())
    {
        sTerrainMgr.UnloadTerrain(m_TerrainData->GetMapId());
    }

    delete m_weatherSystem;
    m_weatherSystem = NULL;
}

/**
 * @brief Load map and VMap data for a specific grid
 * @param gx Grid X coordinate (0-63)
 * @param gy Grid Y coordinate (0-63)
 *
 * Loads terrain data and visual maps for the specified grid coordinates.
 * This is called on-demand when players enter a grid area. The loaded
 * data includes height maps, liquid data, and collision information.
 *
 * @note If the grid is already loaded, this function returns immediately
 */
void Map::LoadMapAndVMap(int gx, int gy)
{
    if (m_bLoadedGrids[gx][gy])
    {
        return;
    }

    if (m_TerrainData->Load(gx, gy))
    {
        m_bLoadedGrids[gx][gy] = true;
    }
}

/**
 * @brief Construct a new Map instance
 * @param id Map ID from Map.dbc
 * @param expiry Time before grid expires (0 for permanent maps)
 * @param InstanceId Instance ID (0 for continents, unique for instances)
 *
 * Initializes a map instance with:
 * - Map entry lookup from DBC
 * - Terrain data loading
 * - Grid state initialization
 * - GUID generators for temporary objects
 * - Eluna Lua state (if enabled)
 *
 * @note This constructor is used for both continents and instanced maps
 */
Map::Map(uint32 id, time_t expiry, uint32 InstanceId)
    : i_mapEntry(sMapStore.LookupEntry(id)),
    i_id(id), i_InstanceId(InstanceId), m_unloadTimer(0),
    m_VisibleDistance(DEFAULT_VISIBILITY_DISTANCE),
    m_cinematicViewerRadius(0.0f), m_persistentState(NULL),
    m_activeNonPlayersIter(m_activeNonPlayers.end()),
    i_gridExpiry(expiry), m_TerrainData(sTerrainMgr.LoadTerrain(id)),
    i_data(NULL)
{
#ifdef ENABLE_ELUNA
    // lua state begins uninitialized
    eluna = nullptr;

    if (sElunaConfig->IsElunaEnabled() && !sElunaConfig->IsElunaCompatibilityMode() && sElunaConfig->ShouldMapLoadEluna(id))
    {
        eluna = new Eluna(this);
    }
#endif

    m_CreatureGuids.Set(sObjectMgr.GetFirstTemporaryCreatureLowGuid());
    m_GameObjectGuids.Set(sObjectMgr.GetFirstTemporaryGameObjectLowGuid());

    for (unsigned int j = 0; j < MAX_NUMBER_OF_GRIDS; ++j)
    {
        for (unsigned int idx = 0; idx < MAX_NUMBER_OF_GRIDS; ++idx)
        {
            // z code
            m_bLoadedGrids[idx][j] = false;
            setNGrid(NULL, idx, j);
        }
    }

    // lets initialize visibility distance for map
    Map::InitVisibilityDistance();

    // add reference for TerrainData object
    m_TerrainData->AddRef();

    m_persistentState = sMapPersistentStateMgr.AddPersistentState(i_mapEntry, GetInstanceId(), 0, IsDungeon());
    m_persistentState->SetUsedByMapState(this);

    m_weatherSystem = new WeatherSystem(this);
#ifdef ENABLE_ELUNA
    if (Eluna* e = GetEluna())
    {
        e->OnCreate(this);
    }
#endif /* ENABLE_ELUNA */
}

/**
 * @brief Initializes the default visibility distance for the map.
 */
void Map::InitVisibilityDistance()
{
    // init visibility for continents
    m_VisibleDistance = World::GetMaxVisibleDistanceOnContinents();
}

/**
 * @brief Registers a cinematic flyover viewer watching this map from a remote
 * camera, extending the packet broadcast radius to its visibility distance.
 *
 * @param radius The flyover visibility distance in yards.
 */
float Map::GetBroadcastRadius() const
{
    return m_cinematicViewerRadius > m_VisibleDistance ? m_cinematicViewerRadius : m_VisibleDistance;
}

void Map::AddCinematicViewer(float radius)
{
    m_cinematicViewerRadii.insert(radius);
    m_cinematicViewerRadius = *m_cinematicViewerRadii.rbegin();
}

/**
 * @brief Unregisters a cinematic flyover viewer; the effective broadcast
 * radius drops to the largest remaining viewer radius, or reverts to the map
 * visibility distance when the last viewer is removed.
 *
 * @param radius The radius this viewer was registered with.
 */
void Map::RemoveCinematicViewer(float radius)
{
    std::multiset<float>::iterator itr = m_cinematicViewerRadii.find(radius);
    if (itr == m_cinematicViewerRadii.end())
    {
        sLog.outError("Map::RemoveCinematicViewer: no viewer registered with radius %.1f on map %u", radius, GetId());
        return;
    }

    m_cinematicViewerRadii.erase(itr);
    m_cinematicViewerRadius = m_cinematicViewerRadii.empty() ? 0.0f : *m_cinematicViewerRadii.rbegin();
}

// Template specialization of utility methods

/**
 * @brief Adds a grid object to the specified cell storage.
 *
 * @tparam T The object type being inserted.
 * @param obj The object to add.
 * @param grid The grid that owns the cell.
 * @param cell The target cell inside the grid.
 */
template<class T>

/**
 * @brief Adds a grid object to the specified cell storage.
 *
 * @tparam T The object type being inserted.
 * @param obj The object to add.
 * @param grid The grid that owns the cell.
 * @param cell The target cell inside the grid.
 */
void Map::AddToGrid(T* obj, NGridType* grid, Cell const& cell)
{
    (*grid)(cell.CellX(), cell.CellY()).template AddGridObject<T>(obj);
}

/**
 * @brief Adds a player to the world object storage of the target cell.
 *
 * @param obj The player to add.
 * @param grid The grid that owns the cell.
 * @param cell The target cell inside the grid.
 */
template<>

/**
 * @brief Adds a player to the world object storage of the target cell.
 *
 * @param obj The player to add.
 * @param grid The grid that owns the cell.
 * @param cell The target cell inside the grid.
 */
void Map::AddToGrid(Player* obj, NGridType* grid, Cell const& cell)
{
    (*grid)(cell.CellX(), cell.CellY()).AddWorldObject(obj);
    grid->incPlayerCount();
}

/**
 * @brief Adds a corpse to either world or grid storage depending on its type.
 *
 * @param obj The corpse to add.
 * @param grid The grid that owns the cell.
 * @param cell The target cell inside the grid.
 */
template<>

/**
 * @brief Adds a corpse to either world or grid storage depending on its type.
 *
 * @param obj The corpse to add.
 * @param grid The grid that owns the cell.
 * @param cell The target cell inside the grid.
 */
void Map::AddToGrid(Corpse* obj, NGridType* grid, Cell const& cell)
{
    // add to world object registry in grid
    if (obj->GetType() != CORPSE_BONES)
    {
        (*grid)(cell.CellX(), cell.CellY()).AddWorldObject(obj);
    }
    // add to grid object store
    else
    {
        (*grid)(cell.CellX(), cell.CellY()).AddGridObject(obj);
    }
}

/**
 * @brief Adds a creature to the proper storage and updates its current cell.
 *
 * @param obj The creature to add.
 * @param grid The grid that owns the cell.
 * @param cell The target cell inside the grid.
 */
template<>

/**
 * @brief Adds a creature to the proper storage and updates its current cell.
 *
 * @param obj The creature to add.
 * @param grid The grid that owns the cell.
 * @param cell The target cell inside the grid.
 */
void Map::AddToGrid(Creature* obj, NGridType* grid, Cell const& cell)
{
    // add to world object registry in grid
    if (obj->IsPet())
    {
        (*grid)(cell.CellX(), cell.CellY()).AddWorldObject<Creature>(obj);
        obj->SetCurrentCell(cell);
    }
    // add to grid object store
    else
    {
        (*grid)(cell.CellX(), cell.CellY()).AddGridObject<Creature>(obj);
        obj->SetCurrentCell(cell);
    }
}

/**
 * @brief Removes a grid object from the specified cell storage.
 *
 * @tparam T The object type being removed.
 * @param obj The object to remove.
 * @param grid The grid that owns the cell.
 * @param cell The source cell inside the grid.
 */
template<class T>

/**
 * @brief Removes a grid object from the specified cell storage.
 *
 * @tparam T The object type being removed.
 * @param obj The object to remove.
 * @param grid The grid that owns the cell.
 * @param cell The source cell inside the grid.
 */
void Map::RemoveFromGrid(T* obj, NGridType* grid, Cell const& cell)
{
    (*grid)(cell.CellX(), cell.CellY()).template RemoveGridObject<T>(obj);
}

/**
 * @brief Removes a player from the world object storage of the target cell.
 *
 * @param obj The player to remove.
 * @param grid The grid that owns the cell.
 * @param cell The source cell inside the grid.
 */
template<>

/**
 * @brief Removes a player from the world object storage of the target cell.
 *
 * @param obj The player to remove.
 * @param grid The grid that owns the cell.
 * @param cell The source cell inside the grid.
 */
void Map::RemoveFromGrid(Player* obj, NGridType* grid, Cell const& cell)
{
    (*grid)(cell.CellX(), cell.CellY()).RemoveWorldObject(obj);
    grid->decPlayerCount();
    if (grid->getPlayerCount() == 0)
    {
        grid->getDowngradeTimer().Reset(sWorld.getConfig(CONFIG_UINT32_LIVINGWORLD_CELL_ENVELOPE_DOWNGRADE_DELAY));
    }
}

/**
 * @brief Removes a corpse from either world or grid storage depending on its type.
 *
 * @param obj The corpse to remove.
 * @param grid The grid that owns the cell.
 * @param cell The source cell inside the grid.
 */
template<>

/**
 * @brief Removes a corpse from either world or grid storage depending on its type.
 *
 * @param obj The corpse to remove.
 * @param grid The grid that owns the cell.
 * @param cell The source cell inside the grid.
 */
void Map::RemoveFromGrid(Corpse* obj, NGridType* grid, Cell const& cell)
{
    // remove from world object registry in grid
    if (obj->GetType() != CORPSE_BONES)
    {
        (*grid)(cell.CellX(), cell.CellY()).RemoveWorldObject(obj);
    }
    // remove from grid object store
    else
    {
        (*grid)(cell.CellX(), cell.CellY()).RemoveGridObject(obj);
    }
}

/**
 * @brief Removes a creature from the proper storage container.
 *
 * @param obj The creature to remove.
 * @param grid The grid that owns the cell.
 * @param cell The source cell inside the grid.
 */
template<>

/**
 * @brief Removes a creature from the proper storage container.
 *
 * @param obj The creature to remove.
 * @param grid The grid that owns the cell.
 * @param cell The source cell inside the grid.
 */
void Map::RemoveFromGrid(Creature* obj, NGridType* grid, Cell const& cell)
{
    // remove from world object registry in grid
    if (obj->IsPet())
    {
        (*grid)(cell.CellX(), cell.CellY()).RemoveWorldObject<Creature>(obj);
    }
    // remove from grid object store
    else
    {
        (*grid)(cell.CellX(), cell.CellY()).RemoveGridObject<Creature>(obj);
    }
}

/**
 * @brief Removes a player from global object access and deletes it.
 *
 * @param pl The player to delete.
 */
void Map::DeleteFromWorld(Player* pl)
{
    sPlayerRegistry.Remove(pl);
    delete pl;
}

void
Map::EnsureGridCreated(const GridPair& p)
{
    if (!getNGrid(p.x_coord, p.y_coord))
    {
        setNGrid(new NGridType(p.x_coord * MAX_NUMBER_OF_GRIDS + p.y_coord, p.x_coord, p.y_coord, i_gridExpiry, sWorld.getConfig(CONFIG_BOOL_GRID_UNLOAD)),
            p.x_coord, p.y_coord);

        // build a linkage between this map and NGridType
        buildNGridLinkage(getNGrid(p.x_coord, p.y_coord));

        getNGrid(p.x_coord, p.y_coord)->SetGridState(GRID_STATE_IDLE);

        // z coord
        int gx = (MAX_NUMBER_OF_GRIDS - 1) - p.x_coord;
        int gy = (MAX_NUMBER_OF_GRIDS - 1) - p.y_coord;

        if (!m_bLoadedGrids[gx][gy])
        {
            LoadMapAndVMap(gx, gy);
        }
    }
}

void
Map::EnsureGridLoadedAtEnter(const Cell& cell, Player* player)
{
    NGridType* grid;

    bool useEnvelope = (player == NULL) && UseLivingWorldCellEnvelope();
    bool loadedNow = false;

    if (useEnvelope)
    {
        EnsureGridCreated(GridPair(cell.GridX(), cell.GridY()));
        loadedNow = EnsureCellEnvelopeLoaded(cell);
    }
    else
    {
        loadedNow = EnsureGridLoaded(cell);
    }

    if (loadedNow)
    {
        grid = getNGrid(cell.GridX(), cell.GridY());

        if (player)
        {
            DEBUG_FILTER_LOG(LOG_FILTER_PLAYER_MOVES, "Player %s enter cell[%u,%u] triggers of loading grid[%u,%u] on map %u", player->GetName(), cell.CellX(), cell.CellY(), cell.GridX(), cell.GridY(), i_id);
        }
        else
        {
            DEBUG_FILTER_LOG(LOG_FILTER_PLAYER_MOVES, "Active object nearby triggers of loading grid [%u,%u] on map %u", cell.GridX(), cell.GridY(), i_id);
        }

        ResetGridExpiry(*getNGrid(cell.GridX(), cell.GridY()), 0.1f);
        grid->SetGridState(GRID_STATE_ACTIVE);
    }
    else
    {
        grid = getNGrid(cell.GridX(), cell.GridY());
    }

    if (player)
    {
        AddToGrid(player, grid, cell);
    }
}

/**
 * @brief Ensures that object data for the grid containing the cell is loaded.
 *
 * @param cell The cell whose grid should be available.
 * @return true if object data was loaded during this call; otherwise false.
 */
bool Map::EnsureGridLoaded(const Cell& cell)
{
    EnsureGridCreated(GridPair(cell.GridX(), cell.GridY()));
    NGridType* grid = getNGrid(cell.GridX(), cell.GridY());

    MANGOS_ASSERT(grid != NULL);
    if (!isGridObjectDataLoaded(cell.GridX(), cell.GridY()))
    {
        bool wasEnvelope = (grid->loadedCellCount() > 0);
        grid->markGridObjectDataLoading(); // re-entrancy guard (upstream semantics)
        ObjectGridLoader loader(*grid, this, cell);
        loader.LoadN(); // loads every not-yet-loaded cell (fills an ENVELOPE grid's remainder)

        // finalise FULL bitset (idempotent; ensures all 256 bits set even though LoadN already set them)
        setGridObjectDataLoaded(true, cell.GridX(), cell.GridY());

        if (wasEnvelope && UseLivingWorldCellEnvelope())
        {
            ++m_cellEnvStats.fills;
        }

        // Add resurrectable corpses to world object list in grid
        sCorpseManager.AddCorpsesToGrid(GridPair(cell.GridX(), cell.GridY()), (*grid)(cell.CellX(), cell.CellY()), this);
        return true;
    }

    return false;
}

/**
 * @brief Loads only the 3x3 cell envelope around centerCell (B-Cell anchor path).
 *
 * Builds the 3x3 block in GLOBAL cell coordinates so it spills correctly across
 * grid boundaries, groups cells by grid, ensures each touched grid exists, and
 * loads just those cells (idempotent). Leaves grids in a partial (ENVELOPE) state
 * — never calls setGridObjectDataLoaded(true). Returns true if anything new was
 * created or loaded (so the caller can set ACTIVE state / reset expiry).
 */
bool Map::EnsureCellEnvelopeLoaded(const Cell& centerCell)
{
    uint32 centerX = LwGridLocalToGlobalCell(centerCell.GridX(), centerCell.CellX());
    uint32 centerY = LwGridLocalToGlobalCell(centerCell.GridY(), centerCell.CellY());

    bool didWork = false;

    for (int dx = -1; dx <= 1; ++dx)
    {
        for (int dy = -1; dy <= 1; ++dy)
        {
            uint32 gcx = LwClampGlobalCell(int(centerX) + dx);
            uint32 gcy = LwClampGlobalCell(int(centerY) + dy);

            CellPair envPair(gcx, gcy);
            Cell envCell(envPair);

            GridPair gp(envCell.GridX(), envCell.GridY());
            if (!getNGrid(gp.x_coord, gp.y_coord))
            {
                EnsureGridCreated(gp);
                didWork = true;
            }

            NGridType* grid = getNGrid(gp.x_coord, gp.y_coord);
            if (grid->isGridObjectDataLoaded())
            {
                continue; // grid already FULL — envelope cells already present
            }
            if (grid->isCellObjectDataLoaded(envCell.CellX(), envCell.CellY()))
            {
                continue;
            }

            ObjectGridLoader loader(*grid, this, envCell);
            loader.LoadCell(envCell.CellX(), envCell.CellY());
            // NOTE: no AddCorpsesToGrid here — envelope grids are background/player-less;
            // corpses are transient and the FULL-load path adds them when a player enters.
            didWork = true;
            ++m_cellEnvStats.envelopeLoads;

            DEBUG_FILTER_LOG(LOG_FILTER_CELL_ENVELOPE, "[CellEnvelope] loaded cell grid[%u,%u]cell[%u,%u] (global %u,%u)", gp.x_coord, gp.y_coord, envCell.CellX(), envCell.CellY(), gcx, gcy);
        }
    }

    return didWork;
}

bool Map::UseLivingWorldCellEnvelope() const
{
    return ShouldUseLivingWorldCellEnvelope(
        sWorld.getConfig(CONFIG_BOOL_LIVINGWORLD_CELL_ENVELOPE_LOAD),
        IsContinent(),
        sWorld.isForceLoadMap(GetId()));
}

/**
 * @brief Forces the grid at the provided coordinates to load and stay locked.
 *
 * @param x The world X coordinate.
 * @param y The world Y coordinate.
 */
void Map::ForceLoadGrid(float x, float y)
{
    if (!IsLoaded(x, y))
    {
        Cell cell(MaNGOS::ComputeCellPair(x, y));
        EnsureGridCreated(GridPair(cell.GridX(), cell.GridY()));
        if (EnsureGridLoaded(cell))
        {
            NGridType* grid = getNGrid(cell.GridX(), cell.GridY());
            ResetGridExpiry(*grid, 0.1f);
            grid->SetGridState(GRID_STATE_ACTIVE);
        }
        getNGrid(cell.GridX(), cell.GridY())->setUnloadExplicitLock(true);
    }
}

/**
 * @brief Adds a player to the map and initializes its visible world state.
 *
 * @param player The player entering the map.
 * @param initialEntry Optional initial-login hook; ordinary map entry passes null.
 * @return Always true after the player has been added.
 */
bool Map::Add(Player* player, InitialWorldEntryHook* initialEntry)
{
    player->GetMapRef().link(this, player);
    player->SetMap(this);

    // update player state for other player and visa-versa
    CellPair p = MaNGOS::ComputeCellPair(player->Where().X(), player->Where().Y());
    Cell cell(p);
    EnsureGridLoadedAtEnter(cell, player);
    PromoteEnvelopeNeighboursToFull(cell.GridX(), cell.GridY());
    player->AddToWorld();

    // The hook needs committed membership to derive the correct world anchor,
    // but must finish its preamble before any object block enters the batch.
    if (initialEntry)
    {
        initialEntry->AfterAddToWorld(*player);
    }

    // Coalesce only a genuine login using the player's own camera. Redirected
    // cameras and non-login map entry retain the established packet path.
    std::optional<InitialWorldUpdateBatch> initialUpdates;
    if (player->GetSession()->PlayerLoading() && player->GetCamera().GetBody() == player)
    {
        initialUpdates.emplace();
    }
    auto* batch = initialUpdates ? &*initialUpdates : nullptr;

    SendInitSelf(player, batch);
    SendInitTransports(player, batch);

    NGridType* grid = getNGrid(cell.GridX(), cell.GridY());
    player->GetViewPoint().Event_AddedToWorld(
        &(*grid)(cell.CellX(), cell.CellY()), player, batch);

    // The owner camera is the sole flush point. Continuing after a missed
    // flush would admit a client with an incomplete initial world.
    if (batch && !batch->WasSent())
    {
        if (!batch->FlushAttempted())
        {
            sLog.outError("Initial object update batch for player %u was not flushed by the owner camera", player->GetGUIDLow());
        }
        player->GetSession()->KickPlayer();
    }
    else
    {
        UpdateObjectVisibility(player, cell, p);
    }

#ifdef ENABLE_ELUNA
    if (Eluna* e = GetEluna())
    {
        e->OnMapChanged(player);
        e->OnPlayerEnter(this, player);
    }
#endif /* ENABLE_ELUNA */

    if (i_data)
    {
        i_data->OnPlayerEnter(player);
    }

    return true;
}

template<class T>
    void Map::Add(T* obj)
{
    MANGOS_ASSERT(obj);

    CellPair p = MaNGOS::ComputeCellPair(obj->Where().X(), obj->Where().Y());
    if (p.x_coord >= TOTAL_NUMBER_OF_CELLS_PER_MAP || p.y_coord >= TOTAL_NUMBER_OF_CELLS_PER_MAP)
    {
        sLog.outError("Map::Add: Object (GUID: %u TypeId: %u) have invalid coordinates X:%f Y:%f grid cell [%u:%u]", obj->GetGUIDLow(), obj->GetTypeId(), obj->Where().X(), obj->Where().Y(), p.x_coord, p.y_coord);
        return;
    }

    obj->SetMap(this);

    Cell cell(p);
    if (obj->IsActiveObject())
    {
        EnsureGridLoadedAtEnter(cell);
    }
    else
    {
        EnsureGridCreated(GridPair(cell.GridX(), cell.GridY()));
    }

    NGridType* grid = getNGrid(cell.GridX(), cell.GridY());
    MANGOS_ASSERT(grid != NULL);

    AddToGrid(obj, grid, cell);
    obj->AddToWorld();

    if (obj->IsActiveObject())
    {
        AddToActive(obj);
    }

    DEBUG_FILTER_LOG(LOG_FILTER_GRID_ADD, "%s enters grid[%u,%u]", obj->GetGuidStr().c_str(), cell.GridX(), cell.GridY());

    obj->GetViewPoint().Event_AddedToWorld(&(*grid)(cell.CellX(), cell.CellY()));
    obj->SetAsNewObject(true);
    UpdateObjectVisibility(obj, cell, p);
    obj->SetAsNewObject(false);
}

/**
 * @brief Broadcasts a packet from a player to nearby visible objects.
 *
 * @param player The source player.
 * @param msg The packet to send.
 * @param to_self True to include the source player in the broadcast.
 */
void Map::MessageBroadcast(Player const* player, WorldPacket* msg, bool to_self)
{
    CellPair p = MaNGOS::ComputeCellPair(player->Where().X(), player->Where().Y());

    if (p.x_coord >= TOTAL_NUMBER_OF_CELLS_PER_MAP || p.y_coord >= TOTAL_NUMBER_OF_CELLS_PER_MAP)
    {
        sLog.outError("Map::MessageBroadcast: Player (GUID: %u) have invalid coordinates X:%f Y:%f grid cell [%u:%u]", player->GetGUIDLow(), player->Where().X(), player->Where().Y(), p.x_coord, p.y_coord);
        return;
    }

    Cell cell(p);
    cell.SetNoCreate();

    if (!loaded(GridPair(cell.data.Part.grid_x, cell.data.Part.grid_y)))
    {
        return;
    }

    MaNGOS::MessageDeliverer post_man(*player, msg, to_self);
    TypeContainerVisitor<MaNGOS::MessageDeliverer, WorldTypeMapContainer > message(post_man);
    cell.Visit(p, message, *this, *player, GetBroadcastRadius());
}

/**
 * @brief Broadcasts a packet from a world object to nearby visible players.
 *
 * @param obj The source world object.
 * @param msg The packet to send.
 */
void Map::MessageBroadcast(WorldObject const* obj, WorldPacket* msg)
{
    CellPair p = MaNGOS::ComputeCellPair(obj->Where().X(), obj->Where().Y());

    if (p.x_coord >= TOTAL_NUMBER_OF_CELLS_PER_MAP || p.y_coord >= TOTAL_NUMBER_OF_CELLS_PER_MAP)
    {
        sLog.outError("Map::MessageBroadcast: Object (GUID: %u TypeId: %u) have invalid coordinates X:%f Y:%f grid cell [%u:%u]", obj->GetGUIDLow(), obj->GetTypeId(), obj->Where().X(), obj->Where().Y(), p.x_coord, p.y_coord);
        return;
    }

    Cell cell(p);
    cell.SetNoCreate();

    if (!loaded(GridPair(cell.data.Part.grid_x, cell.data.Part.grid_y)))
    {
        return;
    }

    // TODO: currently on continents when Visibility.Distance.InFlight > Visibility.Distance.Continents
    // we have alot of blinking mobs because monster move packet send is broken...
    MaNGOS::ObjectMessageDeliverer post_man(msg);
    TypeContainerVisitor<MaNGOS::ObjectMessageDeliverer, WorldTypeMapContainer > message(post_man);
    cell.Visit(p, message, *this, *obj, GetBroadcastRadius());
}

/**
 * @brief Broadcasts a packet from a player to objects within a fixed distance.
 *
 * @param player The source player.
 * @param msg The packet to send.
 * @param dist The broadcast distance.
 * @param to_self True to include the source player in the broadcast.
 * @param own_team_only True to restrict delivery to the player's team.
 */
void Map::MessageDistBroadcast(Player const* player, WorldPacket* msg, float dist, bool to_self, bool own_team_only)
{
    CellPair p = MaNGOS::ComputeCellPair(player->Where().X(), player->Where().Y());

    if (p.x_coord >= TOTAL_NUMBER_OF_CELLS_PER_MAP || p.y_coord >= TOTAL_NUMBER_OF_CELLS_PER_MAP)
    {
        sLog.outError("Map::MessageBroadcast: Player (GUID: %u) have invalid coordinates X:%f Y:%f grid cell [%u:%u]", player->GetGUIDLow(), player->Where().X(), player->Where().Y(), p.x_coord, p.y_coord);
        return;
    }

    Cell cell(p);
    cell.SetNoCreate();

    if (!loaded(GridPair(cell.data.Part.grid_x, cell.data.Part.grid_y)))
    {
        return;
    }

    MaNGOS::MessageDistDeliverer post_man(*player, msg, dist, to_self, own_team_only);
    TypeContainerVisitor<MaNGOS::MessageDistDeliverer , WorldTypeMapContainer > message(post_man);
    cell.Visit(p, message, *this, *player, dist);
}

/**
 * @brief Broadcasts a packet from a world object to nearby players within a distance limit.
 *
 * @param obj The source world object.
 * @param msg The packet to send.
 * @param dist The broadcast distance.
 */
void Map::MessageDistBroadcast(WorldObject const* obj, WorldPacket* msg, float dist)
{
    CellPair p = MaNGOS::ComputeCellPair(obj->Where().X(), obj->Where().Y());

    if (p.x_coord >= TOTAL_NUMBER_OF_CELLS_PER_MAP || p.y_coord >= TOTAL_NUMBER_OF_CELLS_PER_MAP)
    {
        sLog.outError("Map::MessageBroadcast: Object (GUID: %u TypeId: %u) have invalid coordinates X:%f Y:%f grid cell [%u:%u]", obj->GetGUIDLow(), obj->GetTypeId(), obj->Where().X(), obj->Where().Y(), p.x_coord, p.y_coord);
        return;
    }

    Cell cell(p);
    cell.SetNoCreate();

    if (!loaded(GridPair(cell.data.Part.grid_x, cell.data.Part.grid_y)))
    {
        return;
    }

    MaNGOS::ObjectMessageDistDeliverer post_man(*obj, msg, dist);
    TypeContainerVisitor<MaNGOS::ObjectMessageDistDeliverer, WorldTypeMapContainer > message(post_man);
    cell.Visit(p, message, *this, *obj, dist);
}

/**
 * @brief Checks whether the grid and its object data are currently loaded.
 *
 * @param p The grid coordinates to test.
 * @return true if the grid exists and its object data is loaded; otherwise false.
 */
bool Map::loaded(const GridPair& p) const
{
    return (getNGrid(p.x_coord, p.y_coord) && isGridObjectDataLoaded(p.x_coord, p.y_coord));
}

void Map::VisitNearbyCellsOf(WorldObject* obj,
    TypeContainerVisitor<MaNGOS::ObjectUpdater, GridTypeMapContainer> &gridVisitor,
    TypeContainerVisitor<MaNGOS::ObjectUpdater, WorldTypeMapContainer> &worldVisitor)
{
    if (!IsPlaceable(*obj))
    {
        return;
    }

    // lets update mobs/objects in ALL visible cells around player!
    CellArea area = Cell::CalculateCellArea(obj->Where().X(), obj->Where().Y(), GetVisibilityDistance());

    for (uint32 x = area.low_bound.x_coord; x <= area.high_bound.x_coord; ++x)
    {
        for (uint32 y = area.low_bound.y_coord; y <= area.high_bound.y_coord; ++y)
        {
            // marked cells are those that have been visited
            // don't visit the same cell twice
            uint32 cell_id = (y * TOTAL_NUMBER_OF_CELLS_PER_MAP) + x;
            if (!isCellMarked(cell_id))
            {
                markCell(cell_id);
                CellPair pair(x, y);
                Cell cell(pair);
                cell.SetNoCreate();
                Visit(cell, gridVisitor);
                Visit(cell, worldVisitor);
            }
        }
    }
}

/**
 * @brief Updates map sessions, active objects, scripts, and grid states for one tick.
 *
 * @param t_diff The elapsed update time in milliseconds.
 */
void Map::Update(const uint32& t_diff)
{
    /// update worldsessions for existing players
    for (m_mapRefIter = m_mapRefManager.begin(); m_mapRefIter != m_mapRefManager.end(); ++m_mapRefIter)
    {
        Player* plr = m_mapRefIter->getSource();
        if (plr && plr->IsInWorld())
        {
            WorldSession* pSession = plr->GetSession();
            MapSessionFilter updater(pSession);

            pSession->Update(updater);
        }
    }

    /// update players at tick
    for (m_mapRefIter = m_mapRefManager.begin(); m_mapRefIter != m_mapRefManager.end(); ++m_mapRefIter)
    {
        Player* plr = m_mapRefIter->getSource();
        if (plr && plr->IsInWorld())
        {
            WorldObject::UpdateHelper helper(plr);
            helper.Update(t_diff);
        }
    }

    /// update active cells around players and active objects
    resetMarkedCells();

    MaNGOS::ObjectUpdater updater(t_diff);
    // for creature
    TypeContainerVisitor<MaNGOS::ObjectUpdater, GridTypeMapContainer  > grid_object_update(updater);
    // for pets
    TypeContainerVisitor<MaNGOS::ObjectUpdater, WorldTypeMapContainer > world_object_update(updater);

    // the player iterator is stored in the map object
    // to make sure calls to Map::Remove don't invalidate it
    for (m_mapRefIter = m_mapRefManager.begin(); m_mapRefIter != m_mapRefManager.end(); ++m_mapRefIter)
    {
        Player* plr = m_mapRefIter->getSource();

        if (!plr || !plr->IsInWorld())
        {
            continue;
        }

        VisitNearbyCellsOf(plr, grid_object_update, world_object_update);

        // Collect and remove references to creatures too far away from player's m_HostileRefManager
        // Combat state will change on next tick, if case
        if (!IsDungeon() && plr->IsInCombat())
        {
            std::vector<Creature*> _removeList;
            HostileRefManager& href = plr->GetHostileRefManager();
            HostileReference* ref = href.getFirst();

            while (ref)
            {
                if (Unit* unit = ref->getSource()->getOwner())
                {
                    if (unit->ToCreature() && unit->GetMapId() == plr->GetMapId() && !InReach(*unit, *plr, GetVisibilityDistance(), false))
                    {
                        _removeList.push_back(unit->ToCreature());
                    }
                }

                ref = ref->next();
            }

            for (std::vector<Creature*>::iterator it = _removeList.begin(); it != _removeList.end(); ++it)
            {
                (*it)->RemoveAurasByCaster(plr->GetObjectGuid());
                (*it)->_removeAttacker(plr);
                (*it)->GetHostileRefManager().deleteReference(plr);

                href.deleteReference(*it);

                VisitNearbyCellsOf(*it, grid_object_update, world_object_update);
            }
        }
    }

    // non-player active objects
    if (!m_activeNonPlayers.empty())
    {
        for (m_activeNonPlayersIter = m_activeNonPlayers.begin(); m_activeNonPlayersIter != m_activeNonPlayers.end();)
        {
            WorldObject* obj = *m_activeNonPlayersIter;

            // step before processing, in this case if Map::Remove remove next object we correctly
            // step to next-next, and if we step to end() then newly added objects can wait next update.
            ++m_activeNonPlayersIter;

            // skip not in world
            if (!obj || !obj->IsInWorld())
            {
                continue;
            }

            VisitNearbyCellsOf(obj, grid_object_update, world_object_update);
        }
    }

    // Send world objects and item update field changes
    SendObjectUpdates();

    // Don't unload grids if it's battleground, since we may have manually added GOs,creatures, those doesn't load from DB at grid re-load !
    // This isn't really bother us, since as soon as we have instanced BG-s, the whole map unloads as the BG gets ended
    if (!IsBattleGround())
    {
        for (GridRefManager<NGridType>::iterator i = GridRefManager<NGridType>::begin(); i != GridRefManager<NGridType>::end();)
        {
            NGridType* grid = i->getSource();
            GridInfo* info = i->getSource()->getGridInfoRef();
            ++i;                                            // The update might delete the map and we need the next map before the iterator gets invalid
            MANGOS_ASSERT(grid->GetGridState() >= 0 && grid->GetGridState() < MAX_GRID_STATE);
            sMapMgr.UpdateGridState(grid->GetGridState(), *this, *grid, *info, grid->getX(), grid->getY(), t_diff);
        }
    }

    ProcessPendingCellUnloads();

    ///- Process necessary scripts
    if (!m_scriptSchedule.empty())
    {
        ScriptsProcess();
    }

#ifdef ENABLE_ELUNA
    if (Eluna* e = GetEluna())
    {
        if (!sElunaConfig->IsElunaCompatibilityMode())
        {
            e->UpdateEluna(t_diff);
        }

        e->OnMapUpdate(this, t_diff);
    }
#endif /* ENABLE_ELUNA */

    if (i_data)
    {
        i_data->Update(t_diff);
    }

    m_weatherSystem->UpdateWeathers(t_diff);

    // LAST ACT, and it must stay last: every vessel sailing this map takes its tick here,
    // and that tick runs the vessel's deck map nested inside it. A deckhand's spell can
    // drop a dynamic object ashore and a passenger can step off onto this map, so the deck
    // must not run until this map has finished walking its own containers.
    //
    // Not through the grid's ObjectUpdater, though the vessel is a world object: a game
    // object never relocates its cell in this core, so a ship would advance once, drift
    // out of the cell it was filed in and never be visited again -- which is a ship that
    // sits at its first waypoint for ever.
    MapManager::TransportsByMapType::const_iterator sailing =
        sMapMgr.m_TransportsByMap.find(GetId());
    if (sailing != sMapMgr.m_TransportsByMap.end())
    {
        for (Transport* vessel : sailing->second)
        {
            if (vessel->GetMap() == this)
            {
                WorldObject::UpdateHelper helper(vessel);
                helper.Update(t_diff);
            }
        }
    }
}

/**
 * @brief Removes a player from the map and optionally deletes it.
 *
 * @param player The player to remove.
 * @param remove True to fully delete the player object after cleanup.
 */
void Map::Remove(Player* player, bool remove)
{
#ifdef ENABLE_ELUNA
    if (Eluna* e = GetEluna())
    {
        e->OnPlayerLeave(this, player);
    }
#endif /* ENABLE_ELUNA */

    if (i_data)
    {
        i_data->OnPlayerLeave(player);
    }

    if (remove)
    {
        player->CleanupsBeforeDelete();
    }
    else
    {
        player->RemoveFromWorld();
    }

    // this may be called during Map::Update
    // after decrement+unlink, ++m_mapRefIter will continue correctly
    // when the first element of the list is being removed
    // nocheck_prev will return the padding element of the RefManager
    // instead of NULL in the case of prev
    if (m_mapRefIter == player->GetMapRef())
    {
        m_mapRefIter = m_mapRefIter->nocheck_prev();
    }
    player->GetMapRef().unlink();
    CellPair p = MaNGOS::ComputeCellPair(player->Where().X(), player->Where().Y());
    if (p.x_coord >= TOTAL_NUMBER_OF_CELLS_PER_MAP || p.y_coord >= TOTAL_NUMBER_OF_CELLS_PER_MAP)
    {
        // invalid coordinates
        player->ResetMap();

        if (remove)
        {
            DeleteFromWorld(player);
        }

        return;
    }

    Cell cell(p);

    if (!getNGrid(cell.data.Part.grid_x, cell.data.Part.grid_y))
    {
        sLog.outError("Map::Remove() i_grids was NULL x:%d, y:%d", cell.data.Part.grid_x, cell.data.Part.grid_y);
        return;
    }

    DEBUG_FILTER_LOG(LOG_FILTER_PLAYER_MOVES, "Remove player %s from grid[%u,%u]", player->GetName(), cell.GridX(), cell.GridY());
    NGridType* grid = getNGrid(cell.GridX(), cell.GridY());
    MANGOS_ASSERT(grid != NULL);

    RemoveFromGrid(player, grid, cell);

    SendRemoveTransports(player);
    UpdateObjectVisibility(player, cell, p);

#ifdef ENABLE_PLAYERBOTS
    if (!player->GetPlayerbotAI())
    {
        player->ResetMap();
    }
#else
    player->ResetMap();
#endif
    if (remove)
    {
        DeleteFromWorld(player);
    }
}

template<class T>
    void Map::Remove(T* obj, bool remove)
{
    CellPair p = MaNGOS::ComputeCellPair(obj->Where().X(), obj->Where().Y());
    if (p.x_coord >= TOTAL_NUMBER_OF_CELLS_PER_MAP || p.y_coord >= TOTAL_NUMBER_OF_CELLS_PER_MAP)
    {
        sLog.outError("Map::Remove: Object (GUID: %u TypeId:%u) have invalid coordinates X:%f Y:%f grid cell [%u:%u]", obj->GetGUIDLow(), obj->GetTypeId(), obj->Where().X(), obj->Where().Y(), p.x_coord, p.y_coord);
        return;
    }

    Cell cell(p);
    NGridType* grid = getNGrid(cell.GridX(), cell.GridY());
    if (!grid || !grid->isCellObjectDataLoaded(cell.CellX(), cell.CellY()))
    {
        return;
    }

    DEBUG_LOG("Remove object (GUID: %u TypeId:%u) from grid[%u,%u]", obj->GetGUIDLow(), obj->GetTypeId(), cell.data.Part.grid_x, cell.data.Part.grid_y);
    MANGOS_ASSERT(grid != NULL);

    if (obj->IsActiveObject())
    {
        RemoveFromActive(obj);
    }

    if (remove)
    {
        obj->CleanupsBeforeDelete();
    }
    else
    {
        obj->RemoveFromWorld();
    }

    UpdateObjectVisibility(obj, cell, p);                   // i think will be better to call this function while object still in grid, this changes nothing but logically is better(as for me)
    RemoveFromGrid(obj, grid, cell);

    obj->ResetMap();
    if (remove)
    {
        // if option set then object already saved at this moment
        if (!sWorld.getConfig(CONFIG_BOOL_SAVE_RESPAWN_TIME_IMMEDIATELY))
        {
            obj->SaveRespawnTime();
        }

        // Note: In case resurrectable corpse and pet its removed from global lists in own destructor
        delete obj;
    }
}

/**
 * @brief Relocates a player across cells or grids and refreshes visibility state.
 *
 * @param player The player to move.
 * @param x The destination X coordinate.
 * @param y The destination Y coordinate.
 * @param z The destination Z coordinate.
 * @param orientation The destination facing angle.
 */
void Map::PromoteEnvelopeNeighboursToFull(uint32 gridX, uint32 gridY)
{
    if (!UseLivingWorldCellEnvelope())
    {
        return;
    }

    for (int dx = -1; dx <= 1; ++dx)
    {
        for (int dy = -1; dy <= 1; ++dy)
        {
            if (dx == 0 && dy == 0)
            {
                continue;
            }
            int nx = int(gridX) + dx;
            int ny = int(gridY) + dy;
            if (nx < 0 || nx >= MAX_NUMBER_OF_GRIDS || ny < 0 || ny >= MAX_NUMBER_OF_GRIDS)
            {
                continue;
            }
            NGridType* ng = getNGrid(uint32(nx), uint32(ny));
            if (ng && ng->loadedCellCount() > 0 && !ng->isGridObjectDataLoaded())
            {
                Cell promoteCell(CellPair(uint32(nx) * MAX_NUMBER_OF_CELLS, uint32(ny) * MAX_NUMBER_OF_CELLS));
                EnsureGridLoaded(promoteCell);
                ng->SetGridState(GRID_STATE_ACTIVE);
            }
        }
    }
}

/**
 * @brief Promote a single ENVELOPE grid to FULL if a player is in or around it.
 *
 * Companion to PromoteEnvelopeNeighboursToFull (which fires on player add/relocation):
 * this covers the case where an ENVELOPE grid is created/extended NEXT TO a stationary
 * player -- an anchor wandering in (accretion) or being registered active nearby -- so
 * visibility still matches the full-load baseline without the player having to move.
 */
void Map::MaybePromoteEnvelopeGridForPlayer(uint32 gridX, uint32 gridY)
{
    if (!UseLivingWorldCellEnvelope())
    {
        return;
    }
    NGridType* ng = getNGrid(gridX, gridY);
    if (ng && ng->loadedCellCount() > 0 && !ng->isGridObjectDataLoaded() && HasPlayerInOrAroundGrid(gridX, gridY))
    {
        Cell promoteCell(CellPair(gridX * MAX_NUMBER_OF_CELLS, gridY * MAX_NUMBER_OF_CELLS));
        EnsureGridLoaded(promoteCell);
        ng->SetGridState(GRID_STATE_ACTIVE);
    }
}

void Map::PlayerRelocation(Player* player, float x, float y, float z, float orientation)
{
    MANGOS_ASSERT(player);

    CellPair old_val = MaNGOS::ComputeCellPair(player->Where().X(), player->Where().Y());
    CellPair new_val = MaNGOS::ComputeCellPair(x, y);

    Cell old_cell(old_val);
    Cell new_cell(new_val);
    bool same_cell = (new_cell == old_cell);

    player->Place().MoveTo(x, y, z, orientation);
    player->m_movementInfo.ChangePosition(x, y, z, orientation);

    if (old_cell.DiffGrid(new_cell) || old_cell.DiffCell(new_cell))
    {
        DEBUG_FILTER_LOG(LOG_FILTER_PLAYER_MOVES, "Player %s relocation grid[%u,%u]cell[%u,%u]->grid[%u,%u]cell[%u,%u]", player->GetName(), old_cell.GridX(), old_cell.GridY(), old_cell.CellX(), old_cell.CellY(), new_cell.GridX(), new_cell.GridY(), new_cell.CellX(), new_cell.CellY());

        NGridType* oldGrid = getNGrid(old_cell.GridX(), old_cell.GridY());
        RemoveFromGrid(player, oldGrid, old_cell);
        if (!old_cell.DiffGrid(new_cell))
        {
            AddToGrid(player, oldGrid, new_cell);
        }
        else
        {
            EnsureGridLoadedAtEnter(new_cell, player);
        }
        PromoteEnvelopeNeighboursToFull(new_cell.GridX(), new_cell.GridY());

        NGridType* newGrid = getNGrid(new_cell.GridX(), new_cell.GridY());
        player->GetViewPoint().Event_GridChanged(&(*newGrid)(new_cell.CellX(), new_cell.CellY()));
    }

    player->OnRelocated();

    NGridType* newGrid = getNGrid(new_cell.GridX(), new_cell.GridY());
    if (!same_cell && newGrid->GetGridState() != GRID_STATE_ACTIVE)
    {
        ResetGridExpiry(*newGrid, 0.1f);
        newGrid->SetGridState(GRID_STATE_ACTIVE);
    }
}

/**
 * @brief Relocates a creature or falls back to respawn relocation if needed.
 *
 * @param creature The creature to move.
 * @param x The destination X coordinate.
 * @param y The destination Y coordinate.
 * @param z The destination Z coordinate.
 * @param ang The destination facing angle.
 */
void Map::CreatureRelocation(Creature* creature, float x, float y, float z, float ang)
{
    MANGOS_ASSERT(CheckGridIntegrity(creature, false));

    Cell new_cell(MaNGOS::ComputeCellPair(x, y));

    // do move or do move to respawn or remove creature if previous all fail
    if (CreatureCellRelocation(creature, new_cell))
    {
        // update pos
        creature->Place().MoveTo(x, y, z, ang);
        creature->m_movementInfo.ChangePosition(x, y, z, ang);
        creature->OnRelocated();
    }
    // if creature can't be move in new cell/grid (not loaded) move it to repawn cell/grid
    // creature coordinates will be updated and notifiers send
    else if (!CreatureRespawnRelocation(creature))
    {
        // ... or unload (if respawn grid also not loaded)
        DEBUG_FILTER_LOG(LOG_FILTER_CREATURE_MOVES, "Creature (GUID: %u Entry: %u ) can't be move to unloaded respawn grid.", creature->GetGUIDLow(), creature->GetEntry());
    }

    MANGOS_ASSERT(CheckGridIntegrity(creature, true));
}

/**
 * @brief Moves a creature between cells or grids if the destination is available.
 *
 * @param c The creature to relocate.
 * @param new_cell The destination cell.
 * @return true if the creature can be placed in the destination cell; otherwise false.
 */
bool Map::CreatureCellRelocation(Creature* c, const Cell &new_cell)
{
    Cell const& old_cell = c->GetCurrentCell();
    if (old_cell.DiffGrid(new_cell))
    {
        NGridType* destGrid = getNGrid(new_cell.GridX(), new_cell.GridY());
        bool destCellResident = destGrid && destGrid->isCellObjectDataLoaded(new_cell.CellX(), new_cell.CellY());
        if (!c->IsActiveObject() && !loaded(new_cell.gridPair()) && !destCellResident)
        {
            DEBUG_FILTER_LOG(LOG_FILTER_CREATURE_MOVES, "Creature (GUID: %u Entry: %u) attempt move from grid[%u,%u]cell[%u,%u] to unloaded grid[%u,%u]cell[%u,%u].", c->GetGUIDLow(), c->GetEntry(), old_cell.GridX(), old_cell.GridY(), old_cell.CellX(), old_cell.CellY(), new_cell.GridX(), new_cell.GridY(), new_cell.CellX(), new_cell.CellY());
            return false;
        }
        if (!destCellResident)
        {
            EnsureGridLoadedAtEnter(new_cell);
        }
    }

    // B-Cell: never place a non-active creature into a non-resident cell. A same-grid respawn
    // relocation (a wandered creature sent home during teardown) can target a home cell that was
    // already unloaded earlier in the same drain; Map::Visit and Map::Remove both gate on the
    // cell bit, so the creature would be stranded -- frozen and unremovable. Reject here so the
    // caller (CreatureRespawnRelocation -> Unload) deletes + reschedules it instead. Active
    // anchors are exempt: the accretion path below loads their destination envelope first.
    if (!c->IsActiveObject())
    {
        NGridType* ng = getNGrid(new_cell.GridX(), new_cell.GridY());
        if (!ng || !ng->isCellObjectDataLoaded(new_cell.CellX(), new_cell.CellY()))
        {
            return false;
        }
    }

    if (old_cell != new_cell)
    {
        DEBUG_FILTER_LOG(LOG_FILTER_CREATURE_MOVES, "Creature (GUID: %u Entry: %u) moved in grid[%u,%u] from cell[%u,%u] to cell[%u,%u].", c->GetGUIDLow(), c->GetEntry(), old_cell.GridX(), old_cell.GridY(), old_cell.CellX(), old_cell.CellY(), new_cell.CellX(), new_cell.CellY());
        NGridType* oldGrid = getNGrid(old_cell.GridX(), old_cell.GridY());
        NGridType* newGrid = getNGrid(new_cell.GridX(), new_cell.GridY());

        // B-Cell accretion: an active anchor moving inside a partially-loaded
        // (ENVELOPE) grid must have its new 3x3 envelope resident before it lands.
        if (c->IsActiveObject()
            && UseLivingWorldCellEnvelope()
            && !newGrid->isGridObjectDataLoaded())
        {
            // Count/log accretion only when the move actually loaded NEW envelope cells.
            // Otherwise it fires on every boundary crossing (re-entering already-loaded
            // route cells), flooding the log and inflating the counter to "steps taken".
            if (EnsureCellEnvelopeLoaded(new_cell))
            {
                ++m_cellEnvStats.accretions;
                DEBUG_FILTER_LOG(LOG_FILTER_CELL_ENVELOPE, "[CellEnvelope] accretion for active GUID %u into grid[%u,%u]cell[%u,%u]", c->GetGUIDLow(), new_cell.GridX(), new_cell.GridY(), new_cell.CellX(), new_cell.CellY());
                MaybePromoteEnvelopeGridForPlayer(new_cell.GridX(), new_cell.GridY());
            }
        }

        RemoveFromGrid(c, oldGrid, old_cell);
        AddToGrid(c, newGrid, new_cell);
        c->GetViewPoint().Event_GridChanged(&(*newGrid)(new_cell.CellX(), new_cell.CellY()));

        if (c->IsActiveObject() && UseLivingWorldCellEnvelope()
            && !newGrid->isCellObjectDataLoaded(new_cell.CellX(), new_cell.CellY()))
        {
            ++m_cellEnvStats.anomalyAnchorOutside;
            sLog.outError("[CellEnvelope][ANOMALY] active GUID %u Entry %u landed in UNLOADED grid[%u,%u]cell[%u,%u] on map %u", c->GetGUIDLow(), c->GetEntry(), new_cell.GridX(), new_cell.GridY(), new_cell.CellX(), new_cell.CellY(), i_id);
        }

        // B-Cell trailing unload: cells in the anchor's OLD 3x3 envelope but not its
        // NEW one are candidates to reclaim, unless another anchor still covers them.
        if (c->IsActiveObject()
            && UseLivingWorldCellEnvelope()
            && !newGrid->isGridObjectDataLoaded())          // ENVELOPE only (never on a FULL/player grid)
        {
            uint32 oldCX = LwGridLocalToGlobalCell(old_cell.GridX(), old_cell.CellX());
            uint32 oldCY = LwGridLocalToGlobalCell(old_cell.GridY(), old_cell.CellY());
            uint32 newCX = LwGridLocalToGlobalCell(new_cell.GridX(), new_cell.CellX());
            uint32 newCY = LwGridLocalToGlobalCell(new_cell.GridY(), new_cell.CellY());

            for (int dx = -1; dx <= 1; ++dx)
            {
                for (int dy = -1; dy <= 1; ++dy)
                {
                    uint32 gcx = LwClampGlobalCell(int(oldCX) + dx);
                    uint32 gcy = LwClampGlobalCell(int(oldCY) + dy);

                    // still inside the NEW envelope? keep it.
                    if (gcx + 1 >= newCX && gcx <= newCX + 1 && gcy + 1 >= newCY && gcy <= newCY + 1)
                    {
                        continue;
                    }

                    Cell vacated(CellPair(gcx, gcy));
                    NGridType* vg = getNGrid(vacated.GridX(), vacated.GridY());
                    if (!vg || vg->isGridObjectDataLoaded())          // gone or FULL → leave it
                    {
                        continue;
                    }
                    if (!vg->isCellObjectDataLoaded(vacated.CellX(), vacated.CellY()))
                    {
                        continue;
                    }
                    if (IsCellAnchorProtected(vacated.GridX(), vacated.GridY(), vacated.CellX(), vacated.CellY()))
                    {
                        continue;                                     // another anchor still needs it
                    }

                    bool alreadyPending = false;
                    for (const auto& p : m_pendingCellUnloads)
                    {
                        if (p.gridX == vacated.GridX() && p.gridY == vacated.GridY() && p.cellX == vacated.CellX() && p.cellY == vacated.CellY())
                        {
                            alreadyPending = true;
                            break;
                        }
                    }
                    if (!alreadyPending)
                    {
                        m_pendingCellUnloads.push_back({vacated.GridX(), vacated.GridY(), vacated.CellX(), vacated.CellY()});
                    }
                    ++m_cellEnvStats.trailingUnloads;
                }
            }
        }
    }
    return true;
}

/**
 * @brief Moves a creature back to its respawn cell and reinitializes motion.
 *
 * @param c The creature to relocate.
 * @return true if the respawn relocation succeeded; otherwise false.
 */
bool Map::CreatureRespawnRelocation(Creature* c)
{
    float resp_x, resp_y, resp_z, resp_o;
    resp_x = c->Spawn().X();
    resp_y = c->Spawn().Y();
    resp_z = c->Spawn().Z();
    resp_o = c->Spawn().Facing();

    CellPair resp_val = MaNGOS::ComputeCellPair(resp_x, resp_y);
    Cell resp_cell(resp_val);

    c->CombatStop();
    c->GetMotionMaster()->Clear();

    DEBUG_FILTER_LOG(LOG_FILTER_CREATURE_MOVES, "Creature (GUID: %u Entry: %u) will moved from grid[%u,%u]cell[%u,%u] to respawn grid[%u,%u]cell[%u,%u].", c->GetGUIDLow(), c->GetEntry(), c->GetCurrentCell().GridX(), c->GetCurrentCell().GridY(), c->GetCurrentCell().CellX(), c->GetCurrentCell().CellY(), resp_cell.GridX(), resp_cell.GridY(), resp_cell.CellX(), resp_cell.CellY());

    // teleport it to respawn point (like normal respawn if player see)
    if (CreatureCellRelocation(c, resp_cell))
    {
        c->Place().MoveTo(resp_x, resp_y, resp_z, resp_o);
        c->m_movementInfo.ChangePosition(resp_x, resp_y, resp_z, resp_o);
        c->GetMotionMaster()->Initialize();                 // prevent possible problems with default move generators
        c->OnRelocated();
        return true;
    }
    else
    {
        return false;
    }
}

/**
 * @brief Returns a FULL anchor grid to ENVELOPE state: tears down every loaded cell
 *        NOT covered by an active anchor's 3x3 envelope, then clears the grid-FULL
 *        flag. Reclaims the memory a player visit had promoted to full.
 */
void Map::DowngradeGridToEnvelope(NGridType* grid, uint32 gridX, uint32 gridY)
{
    for (uint32 cx = 0; cx < MAX_NUMBER_OF_CELLS; ++cx)
    {
        for (uint32 cy = 0; cy < MAX_NUMBER_OF_CELLS; ++cy)
        {
            if (!grid->isCellObjectDataLoaded(cx, cy))
            {
                continue;
            }
            if (IsCellAnchorProtected(gridX, gridY, cx, cy))
            {
                continue;
            }
            m_pendingCellUnloads.push_back({gridX, gridY, cx, cy});
        }
    }

    grid->setGridObjectDataLoaded(false); // FULL flag off → ENVELOPE (surviving cells keep their bits)
    ++m_cellEnvStats.downgrades;

    DEBUG_FILTER_LOG(LOG_FILTER_CELL_ENVELOPE, "[CellEnvelope] downgraded grid[%u,%u] to ENVELOPE on map %u (loaded cells now %u)", gridX, gridY, i_id, grid->loadedCellCount());
}

/**
 * @brief Returns true if the cell lies within any active anchor's 3x3 envelope.
 *
 * Safety check: a cell must NOT be torn down while it is still covered by an
 * active anchor, or it would despawn the anchor itself (or its neighbours).
 */
bool Map::IsCellAnchorProtected(uint32 gridX, uint32 gridY, uint32 cellX, uint32 cellY) const
{
    uint32 targetGX = LwGridLocalToGlobalCell(gridX, cellX);
    uint32 targetGY = LwGridLocalToGlobalCell(gridY, cellY);

    for (ActiveNonPlayers::const_iterator it = m_activeNonPlayers.begin(); it != m_activeNonPlayers.end(); ++it)
    {
        WorldObject* obj = *it;
        if (!obj || !obj->IsInWorld())
        {
            continue;
        }

        // Cheap reject: a 3x3 envelope reaches at most one grid away, so skip anchors
        // whose grid is >1 from the target grid before the per-cell test.
        GridPair ap = MaNGOS::ComputeGridPair(obj->Where().X(), obj->Where().Y());
        if (ap.x_coord + 1 < gridX || ap.x_coord > gridX + 1
            || ap.y_coord + 1 < gridY || ap.y_coord > gridY + 1)
        {
            continue;
        }

        CellPair cp = MaNGOS::ComputeCellPair(obj->Where().X(), obj->Where().Y());
        // anchor's 3x3 envelope in global cell coords
        if (targetGX + 1 >= cp.x_coord && targetGX <= cp.x_coord + 1
            && targetGY + 1 >= cp.y_coord && targetGY <= cp.y_coord + 1)
        {
            return true;
        }
    }
    return false;
}

/**
 * @brief Returns true if a player is in the given grid or any of its 8 neighbours.
 *
 * A player's visibility force-loads the grids it can see into (<= 1 grid away), so a
 * grid is "needed FULL" if any player is in or adjacent to it -- not only when a player
 * is physically inside it. Used to gate the B-Cell FULL->ENVELOPE downgrade so a grid a
 * nearby player can see is never torn down (which otherwise thrashes load/unload).
 */
bool Map::HasPlayerInOrAroundGrid(uint32 gridX, uint32 gridY) const
{
    for (int dx = -1; dx <= 1; ++dx)
    {
        for (int dy = -1; dy <= 1; ++dy)
        {
            int gx = int(gridX) + dx;
            int gy = int(gridY) + dy;
            if (gx < 0 || gy < 0 || gx >= int(MAX_NUMBER_OF_GRIDS) || gy >= int(MAX_NUMBER_OF_GRIDS))
            {
                continue;
            }
            NGridType* g = getNGrid(uint32(gx), uint32(gy));
            if (g && g->getPlayerCount() > 0)
            {
                return true;
            }
        }
    }
    return false;
}

/**
 * @brief Read-only: true if the specific cell containing (x,y) has its DB objects loaded.
 *
 * Unlike IsLoaded()/loaded() (which report the whole-grid FULL flag), this is true for a
 * single envelope cell in an otherwise-partial grid. Never loads anything.
 */
bool Map::IsCellLoaded(float x, float y) const
{
    Cell cell(MaNGOS::ComputeCellPair(x, y));
    NGridType* grid = getNGrid(cell.GridX(), cell.GridY());
    return grid && grid->isCellObjectDataLoaded(cell.CellX(), cell.CellY());
}

/**
 * @brief Tears down a single cell's DB objects (B-Cell unload-side primitive).
 *
 * Mirrors the grid-unload sequence (stop → respawn-relocate → unload) but scoped
 * to one cell, and does NOT delete the NGrid or unload terrain. Idempotent: a no-op
 * on an already-unloaded cell. Callers MUST ensure the cell is anchor/player-free
 * (see IsCellAnchorProtected) before calling.
 *
 * NOTE: Resurrectable player corpses are world objects (WorldTypeMapContainer) and
 * are NOT touched by this cell teardown — only GridTypeMapContainer objects are
 * unloaded. Verified: bones in the grid container are cleaned up; corpses survive.
 */
void Map::UnloadCell(NGridType* grid, uint32 cellX, uint32 cellY)
{
    if (!grid->isCellObjectDataLoaded(cellX, cellY))
    {
        return;
    }

    // stop combat / clear dynobjects for creatures in the cell
    ObjectGridStoper stoper(*grid);
    stoper.Stop((*grid)(cellX, cellY));
    RemoveAllObjectsInRemoveList();

    // relocate creatures whose respawn point is in a different grid (mirrors grid unload)
    ObjectGridUnloader unloader(*grid);
    unloader.MoveToRespawnCell(cellX, cellY);

    // pets are world objects: Unload() would leave them behind in the unloaded cell
    unloader.UnsummonCreaturePets((*grid)(cellX, cellY));
    RemoveAllObjectsInRemoveList();

    // delete remaining objects in the cell (saves respawn time, removes from world)
    unloader.Unload((*grid)(cellX, cellY));
    RemoveAllObjectsInRemoveList();

    grid->setCellObjectDataLoaded(cellX, cellY, false);
    ++m_cellEnvStats.cellsUnloaded;

    DEBUG_FILTER_LOG(LOG_FILTER_CELL_ENVELOPE, "[CellEnvelope] unloaded cell grid[%u,%u]cell[%u,%u] on map %u", grid->getX(), grid->getY(), cellX, cellY, i_id);
}

/**
 * @brief Drain any cell-unload requests queued during the update iteration.
 *
 * Re-checks residency and anchor protection at drain time because state may
 * have changed since the request was enqueued.
 */
void Map::ProcessPendingCellUnloads()
{
    for (const auto& entry : m_pendingCellUnloads)
    {
        // Re-resolve the grid by coords: it may have been unloaded (and the NGrid
        // freed) between enqueue and drain, so a stored raw pointer could dangle.
        NGridType* grid = getNGrid(entry.gridX, entry.gridY);
        if (!grid)
        {
            continue;
        }
        if (!grid->isCellObjectDataLoaded(entry.cellX, entry.cellY))
        {
            continue;
        }
        if (IsCellAnchorProtected(entry.gridX, entry.gridY, entry.cellX, entry.cellY))
        {
            continue;
        }
        UnloadCell(grid, entry.cellX, entry.cellY);
    }
    m_pendingCellUnloads.clear();
}

/**
 * @brief Unloads a grid and its terrain data when it is safe to do so.
 *
 * @param x The grid X coordinate.
 * @param y The grid Y coordinate.
 * @param pForce True to unload even if nearby active objects exist.
 * @return true if the grid was unloaded; otherwise false.
 */
bool Map::UnloadGrid(const uint32& x, const uint32& y, bool pForce)
{
    NGridType* grid = getNGrid(x, y);
    MANGOS_ASSERT(grid != NULL);

    {
        if (!pForce && ActiveObjectsNearGrid(x, y))
        {
            return false;
        }

        DEBUG_FILTER_LOG(LOG_FILTER_MAP_LOADING, "Unloading grid[%u,%u] for map %u", x, y, i_id);
        ObjectGridUnloader unloader(*grid);

        // Finish remove and delete all creatures with delayed remove before moving to respawn grids
        // Must know real mob position before move
        RemoveAllObjectsInRemoveList();

        // move creatures to respawn grids if this is diff.grid or to remove list
        unloader.MoveToRespawnN();

        // pets are world objects: UnloadN() would leave them behind in the deleted grid
        unloader.UnsummonCreaturePetsN();

        // Finish remove and delete all creatures with delayed remove before unload
        RemoveAllObjectsInRemoveList();

        unloader.UnloadN();
        delete getNGrid(x, y);
        setNGrid(NULL, x, y);
    }

    int gx = (MAX_NUMBER_OF_GRIDS - 1) - x;
    int gy = (MAX_NUMBER_OF_GRIDS - 1) - y;

    // unload GridMap - it is reference-countable so will be deleted safely when lockCount < 1
    // also simply set Map's pointer to corresponding GridMap object to NULL
    if (m_bLoadedGrids[gx][gy])
    {
        m_bLoadedGrids[gx][gy] = false;
        m_TerrainData->Unload(gx, gy);
    }

    DEBUG_FILTER_LOG(LOG_FILTER_MAP_LOADING, "Unloading grid[%u,%u] for map %u finished", x, y, i_id);
    return true;
}

/**
 * @brief Unloads every currently loaded grid on the map.
 *
 * @param pForce True to force unloading regardless of active objects.
 */
void Map::UnloadAll(bool pForce)
{
    for (GridRefManager<NGridType>::iterator i = GridRefManager<NGridType>::begin(); i != GridRefManager<NGridType>::end();)
    {
        NGridType& grid(*i->getSource());
        ++i;
        UnloadGrid(grid.getX(), grid.getY(), pForce);       // deletes the grid and removes it from the GridRefManager
    }
}

/**
 * @brief Verifies that a creature's stored cell matches its coordinates.
 *
 * @param c The creature to validate.
 * @param moved True when validating after relocation.
 * @return Always true after optionally logging inconsistencies.
 */
bool Map::CheckGridIntegrity(Creature* c, bool moved) const
{
    Cell const& cur_cell = c->GetCurrentCell();

    CellPair xy_val = MaNGOS::ComputeCellPair(c->Where().X(), c->Where().Y());
    Cell xy_cell(xy_val);
    if (xy_cell != cur_cell)
    {
        sLog.outError("Creature (GUIDLow: %u) X: %f Y: %f (%s) in grid[%u,%u]cell[%u,%u] instead grid[%u,%u]cell[%u,%u]",
            c->GetGUIDLow(),
            c->Where().X(), c->Where().Y(), (moved ? "final" : "original"),
            cur_cell.GridX(), cur_cell.GridY(), cur_cell.CellX(), cur_cell.CellY(),
            xy_cell.GridX(),  xy_cell.GridY(),  xy_cell.CellX(),  xy_cell.CellY());
        return true;                                        // not crash at error, just output error in debug mode
    }

    return true;
}

/**
 * @brief Returns the localized map name.
 *
 * @return const char* The map name or a fallback placeholder.
 */
const char* Map::GetMapName() const
{
    return i_mapEntry ? i_mapEntry->MapName_lang[sWorld.GetDefaultDbcLocale()] : "UNNAMEDMAP\x0";
}

/**
 * @brief Updates visibility changes for players around the specified object.
 *
 * @param obj The object whose visibility changed.
 * @param cell The cell used as the visit origin.
 * @param cellpair The cell coordinates corresponding to the object.
 */
void Map::UpdateObjectVisibility(WorldObject* obj, Cell cell, CellPair cellpair)
{
    cell.SetNoCreate();
    MaNGOS::VisibleChangesNotifier notifier(*obj);
    TypeContainerVisitor<MaNGOS::VisibleChangesNotifier, WorldTypeMapContainer > player_notifier(notifier);
    cell.Visit(cellpair, player_notifier, *this, *obj, GetVisibilityDistance());
}

/**
 * @brief Sends the initial create data that lets a player see its own world state.
 *
 * @param player The player receiving the initialization packets.
 */
void Map::SendInitSelf(Player* player, InitialWorldUpdateBatch* batch)
{
    DETAIL_LOG("Creating player data for himself %u", player->GetGUIDLow());

    UpdateData localData;
    UpdateData& data = batch ? batch->Data() : localData;

    bool hasTransport = false;

    // attach to player data current transport data
    if (Transport* transport = player->GetTransport())
    {
        hasTransport = true;
        if (batch)
        {
            batch->MarkTransport();
        }
        transport->BuildCreateUpdateBlockForPlayer(&data, player);

        // The vessel is the only thing that can announce her crew -- including to the man
        // who has just stepped aboard her.
        if (TransportMap* hull = transport->AsMap())
        {
            hull->AppendCrewCreateBlocks(data, player);
        }
    }

    // build data for self presence in world at own client (one time for map)
    player->BuildCreateUpdateBlockForPlayer(&data, player);

    if (batch)
    {
        // The owner camera sweep appends nearby objects and performs the one
        // flush after every self, inventory, and vessel block is present.
        return;
    }

    WorldPacket packet;
    data.BuildPacket(&packet, hasTransport);
    player->GetSession()->SendPacket(&packet);
}

/**
 * @brief Sends create packets for transports visible to a player entering the map.
 *
 * @param player The player receiving transport initialization data.
 */
void Map::SendInitTransports(Player* player, InitialWorldUpdateBatch* batch)
{
    // A player joining a map takes possession of every vessel on it -- one of the four
    // events that carry transport visibility. No distance, no grid: you share her map, you
    // have her. The client sails her into view from the path itself.
    // ON A DECK, the only vessel that matters is the one this map IS. Vessels are filed
    // under the WORLD map they sail, so the lookup below finds nothing here -- and a player
    // logging in aboard was handed no hull at all, which is a man standing in mid-air.
    if (TransportMap* hull = AsTransport())
    {
        if (batch)
        {
            TransportMap::AppendVesselCreateBlocks(hull->Vessel(), player, batch->Data());
            batch->MarkTransport();
        }
        else
        {
            TransportMap::AnnounceVessel(hull->Vessel(), player);
        }
        return;
    }

    // Keyed on i_id -- the map doing the sending -- not on the player's own map id, which
    // during a teleport is not yet this one. find(), not operator[]: the subscript inserts
    // an empty set into a container every map shares.
    MapManager::TransportsByMapType::const_iterator vessels = sMapMgr.m_TransportsByMap.find(i_id);
    if (vessels == sMapMgr.m_TransportsByMap.end())
    {
        return;
    }

    for (Transport* vessel : vessels->second)
    {
        // Our own vessel came from SendInitSelf, ahead of our own body, so we already
        // stand on something by the time our block lands. Skip it here.
        if (vessel == player->GetTransport() || vessel->GetMapId() != i_id)
        {
            continue;
        }

        if (batch)
        {
            TransportMap::AppendVesselCreateBlocks(vessel, player, batch->Data());
            batch->MarkTransport();
        }
        else
        {
            TransportMap::AnnounceVessel(vessel, player);
        }
    }
}

/**
 * @brief Sends out-of-range updates for transports no longer visible to the player.
 *
 * @param player The player receiving transport removal updates.
 */
void Map::SendRemoveTransports(Player* player)
{
    MapManager::TransportsByMapType& tmap = sMapMgr.m_TransportsByMap;

    if (tmap.find(player->GetMapId()) != tmap.end())
    {
        UpdateData transData;
        MapManager::TransportSet& tset = tmap[player->GetMapId()];

        // except used transport
        for (MapManager::TransportSet::const_iterator i = tset.begin(); i != tset.end(); ++i)
        {
            if ((*i) != player->GetTransport() && (*i)->GetMapId() != i_id)
            {
                (*i)->BuildOutOfRangeUpdateBlock(&transData);
            }
        }

        WorldPacket packet;
        transData.BuildPacket(&packet);
        player->GetSession()->SendPacket(&packet);
    }

}

/**
 * @brief Stores a grid pointer at the specified grid coordinates.
 *
 * @param grid The grid pointer to store.
 * @param x The grid X coordinate.
 * @param y The grid Y coordinate.
 */
inline void Map::setNGrid(NGridType* grid, uint32 x, uint32 y)
{
    if (x >= MAX_NUMBER_OF_GRIDS || y >= MAX_NUMBER_OF_GRIDS)
    {
        sLog.outError("map::setNGrid() Invalid grid coordinates found: %d, %d!", x, y);
        MANGOS_ASSERT(false);
    }
    i_grids[x][y] = grid;
}

/**
 * @brief Queues a world object for deferred removal from the map.
 *
 * @param obj The object scheduled for cleanup and deletion.
 */
void Map::AddObjectToRemoveList(WorldObject* obj)
{
    MANGOS_ASSERT(obj->GetMapId() == GetId() && obj->GetInstanceId() == GetInstanceId());

#ifdef ENABLE_ELUNA
    if (Eluna* e = GetEluna())
    {
        if (Creature* creature = obj->ToCreature())
        {
            e->OnRemove(creature);
        }
        else if (GameObject* gameobject = obj->ToGameObject())
        {
            e->OnRemove(gameobject);
        }
    }
#endif /* ENABLE_ELUNA */

    obj->CleanupsBeforeDelete();                            // remove or simplify at least cross referenced links

    i_objectsToRemove.insert(obj);
    // DEBUG_LOG("Object (GUID: %u TypeId: %u ) added to removing list.",obj->GetGUIDLow(),obj->GetTypeId());
}

/**
 * @brief Processes and removes every object queued for deferred deletion.
 */
void Map::RemoveAllObjectsInRemoveList()
{
    if (i_objectsToRemove.empty())
    {
        return;
    }

    // DEBUG_LOG("Object remover 1 check.");
    while (!i_objectsToRemove.empty())
    {
        WorldObject* obj = *i_objectsToRemove.begin();
        i_objectsToRemove.erase(i_objectsToRemove.begin());

        switch (obj->GetTypeId())
        {
            case TYPEID_CORPSE:
            {
                // ??? WTF
                Corpse* corpse = GetCorpse(obj->GetObjectGuid());
                if (!corpse)
                {
                    sLog.outError("Try delete corpse/bones %u that not in map", obj->GetGUIDLow());
                }
                else
                {
                    Remove(corpse, true);
                }
                break;
            }
            case TYPEID_DYNAMICOBJECT:
                Remove((DynamicObject*)obj, true);
                break;
            case TYPEID_GAMEOBJECT:
                Remove((GameObject*)obj, true);
                break;
            case TYPEID_UNIT:
                Remove((Creature*)obj, true);
                break;
            default:
                sLog.outError("Non-grid object (TypeId: %u) in grid object removing list, ignored.", obj->GetTypeId());
                break;
        }
    }
    // DEBUG_LOG("Object remover 2 check.");
}

/**
 * @brief Counts non-gamemaster players currently present on the map.
 *
 * @return uint32 The number of non-GM players.
 */
uint32 Map::GetPlayersCountExceptGMs() const
{
    uint32 count = 0;
    for (MapRefManager::const_iterator itr = m_mapRefManager.begin(); itr != m_mapRefManager.end(); ++itr)
    {
        if (!itr->getSource()->isGameMaster())
        {
            ++count;
        }
    }
    return count;
}

/**
 * @brief Sends a packet to every player currently on the map.
 *
 * @param data The packet to broadcast.
 */
void Map::SendToPlayers(WorldPacket const* data) const
{
    for (MapRefManager::const_iterator itr = m_mapRefManager.begin(); itr != m_mapRefManager.end(); ++itr)
    {
        itr->getSource()->GetSession()->SendPacket(data);
    }
}

/**
 * @brief Sends a packet to all players in a specific zone on the map.
 *
 * @param data The packet to send.
 * @param zoneId The zone identifier used to filter recipients.
 * @return true if at least one player received the packet; otherwise false.
 */
bool Map::SendToPlayersInZone(WorldPacket const* data, uint32 zoneId) const
{
    bool foundPlayer = false;
    for (MapRefManager::const_iterator itr = m_mapRefManager.begin(); itr != m_mapRefManager.end(); ++itr)
    {
        if (itr->getSource()->GetTerrain()->GetZoneId(itr->getSource()->Where().X(), itr->getSource()->Where().Y(), itr->getSource()->Where().Z()) == zoneId)
        {
            itr->getSource()->GetSession()->SendPacket(data);
            foundPlayer = true;
        }
    }
    return foundPlayer;
}

/**
 * @brief Checks whether players or active objects are close enough to keep a grid loaded.
 *
 * @param x The grid X coordinate.
 * @param y The grid Y coordinate.
 * @return true if nearby activity prevents unloading; otherwise false.
 */
bool Map::ActiveObjectsNearGrid(uint32 x, uint32 y) const
{
    MANGOS_ASSERT(x < MAX_NUMBER_OF_GRIDS);
    MANGOS_ASSERT(y < MAX_NUMBER_OF_GRIDS);

    CellPair cell_min(x * MAX_NUMBER_OF_CELLS, y * MAX_NUMBER_OF_CELLS);
    CellPair cell_max(cell_min.x_coord + MAX_NUMBER_OF_CELLS, cell_min.y_coord + MAX_NUMBER_OF_CELLS);

    // we must find visible range in cells so we unload only non-visible cells...
    float viewDist = GetVisibilityDistance();
    int cell_range = (int)ceilf(viewDist / SIZE_OF_GRID_CELL) + 1;

    cell_min << cell_range;
    cell_min -= cell_range;
    cell_max >> cell_range;
    cell_max += cell_range;

    for (MapRefManager::const_iterator iter = m_mapRefManager.begin(); iter != m_mapRefManager.end(); ++iter)
    {
        Player* plr = iter->getSource();

        CellPair p = MaNGOS::ComputeCellPair(plr->Where().X(), plr->Where().Y());
        if ((cell_min.x_coord <= p.x_coord && p.x_coord <= cell_max.x_coord) &&
            (cell_min.y_coord <= p.y_coord && p.y_coord <= cell_max.y_coord))
        {
            return true;
        }
    }

    for (ActiveNonPlayers::const_iterator iter = m_activeNonPlayers.begin(); iter != m_activeNonPlayers.end(); ++iter)
    {
        WorldObject* obj = *iter;

        CellPair p = MaNGOS::ComputeCellPair(obj->Where().X(), obj->Where().Y());
        if ((cell_min.x_coord <= p.x_coord && p.x_coord <= cell_max.x_coord) &&
            (cell_min.y_coord <= p.y_coord && p.y_coord <= cell_max.y_coord))
        {
            return true;
        }
    }

    return false;
}

/**
 * @brief Marks a non-player world object as active and protects relevant grids from unloading.
 *
 * @param obj The active object to register.
 */
void Map::AddToActive(WorldObject* obj)
{
    // One lock on the spawn grid per object. A creature that becomes active in its
    // own AddToWorld() is added there, and again by the code that put it on the map.
    if (!m_activeNonPlayers.insert(obj).second)
    {
        return;
    }

    Cell cell = Cell(MaNGOS::ComputeCellPair(obj->Where().X(), obj->Where().Y()));
    EnsureGridLoadedAtEnter(cell); // player==null → envelope when CellEnvelopeLoad is on
    MaybePromoteEnvelopeGridForPlayer(cell.GridX(), cell.GridY());

    // also not allow unloading spawn grid to prevent creating creature clone at load
    if (obj->GetTypeId() == TYPEID_UNIT)
    {
        Creature* c = (Creature*)obj;

        if (!c->IsPet() && c->HasStaticDBSpawnData())
        {
            float x, y, z;
            x = c->Spawn().X();
    y = c->Spawn().Y();
    z = c->Spawn().Z();
            GridPair p = MaNGOS::ComputeGridPair(x, y);
            if (getNGrid(p.x_coord, p.y_coord))
            {
                getNGrid(p.x_coord, p.y_coord)->incUnloadActiveLock();
            }
            else
            {
                GridPair p2 = MaNGOS::ComputeGridPair(c->Where().X(), c->Where().Y());
                sLog.outError("Active creature (GUID: %u Entry: %u) added to grid[%u,%u] but spawn grid[%u,%u] not loaded.",
                    c->GetGUIDLow(), c->GetEntry(), p.x_coord, p.y_coord, p2.x_coord, p2.y_coord);
            }
        }
    }
}

/**
 * @brief Unregisters an active non-player object and releases any unload locks it added.
 *
 * @param obj The active object to remove.
 */
void Map::RemoveFromActive(WorldObject* obj)
{
    ActiveNonPlayers::iterator itr = m_activeNonPlayers.find(obj);
    if (itr == m_activeNonPlayers.end())
    {
        return;                                             // never added, so it holds no lock
    }

    // Map::Update for active object in proccess
    if (itr == m_activeNonPlayersIter)
    {
        ++m_activeNonPlayersIter;
    }

    m_activeNonPlayers.erase(itr);

    // also allow unloading spawn grid
    if (obj->GetTypeId() == TYPEID_UNIT)
    {
        Creature* c = (Creature*)obj;

        // and the grid it is in now: a creature that changed cell while it was active
        // is counted there, and nothing takes it off that count once it is inactive
        Cell const& cell = c->GetCurrentCell();
        if (NGridType* grid = getNGrid(cell.GridX(), cell.GridY()))
        {
            (*grid)(cell.CellX(), cell.CellY()).RemoveActiveObject(c);
        }

        if (!c->IsPet() && c->HasStaticDBSpawnData())
        {
            float x, y, z;
            x = c->Spawn().X();
    y = c->Spawn().Y();
    z = c->Spawn().Z();
            GridPair p = MaNGOS::ComputeGridPair(x, y);
            if (getNGrid(p.x_coord, p.y_coord))
            {
                getNGrid(p.x_coord, p.y_coord)->decUnloadActiveLock();
            }
            else
            {
                GridPair p2 = MaNGOS::ComputeGridPair(c->Where().X(), c->Where().Y());
                sLog.outError("Active creature (GUID: %u Entry: %u) removed from grid[%u,%u] but spawn grid[%u,%u] not loaded.",
                    c->GetGUIDLow(), c->GetEntry(), p.x_coord, p.y_coord, p2.x_coord, p2.y_coord);
            }
        }
    }
}

/**
 * @brief Creates and optionally loads script instance data for the map.
 *
 * @param load True to load persisted state from the database; otherwise initialize a fresh instance.
 */
void Map::CreateInstanceData(bool load)
{
    if (i_data != NULL)
    {
        return;
    }

#ifdef ENABLE_ELUNA
    if (Eluna* e = GetEluna())
    {
        i_data = e->GetInstanceData(this);
    }
#endif /* ENABLE_ELUNA */

    uint32 i_script_id = 0;
    if (!i_data)
    {
        i_script_id = GetScriptId();

        if (!i_script_id)
        {
            return;
        }

        i_data = sScriptMgr.CreateInstanceData(this);
        if (!i_data)
        {
            return;
        }
    }

    if (load)
    {
        // TODO: make a global storage for this
        QueryResult* result;

        if (Instanceable())
        {
            result = CharacterDatabase.PQuery("SELECT `data` FROM `instance` WHERE `id` = '%u'", i_InstanceId);
        }
        else
        {
            result = CharacterDatabase.PQuery("SELECT `data` FROM `world` WHERE `map` = '%u'", GetId());
        }

        if (result)
        {
            Field* fields = result->Fetch();
            const char* data = fields[0].GetString();
            if (data)
            {
                DEBUG_LOG("Loading instance data for `%s` (Map: %u Instance: %u)", sScriptMgr.GetScriptName(i_script_id), GetId(), i_InstanceId);
                i_data->Load(data);
            }
            delete result;
        }
        else
        {
            // for non-instanceable map always add data to table if not found, later code expected that for map in `word` exist always after load
            if (!Instanceable())
            {
                CharacterDatabase.PExecute("INSERT INTO `world` VALUES ('%u', '')", GetId());
            }
        }
    }
    else
    {
        DEBUG_LOG("New instance data, \"%s\" ,initialized!", sScriptMgr.GetScriptName(i_script_id));
        i_data->Initialize();
    }
}

/**
 * @brief Teleports every player on the map to the requested fallback location.
 *
 * @param loc The destination type used for teleportation.
 */
void Map::TeleportAllPlayersTo(TeleportLocation loc)
{
    while (HavePlayers())
    {
        if (Player* plr = m_mapRefManager.getFirst()->getSource())
        {
            // Teleport to specified location and removes the player from this map (if the map exists).
            // Todo : we can add some specific location if needed (ex: map exit location for dungeon)
            switch (loc)
            {
                case TELEPORT_LOCATION_HOMEBIND:
                    plr->TeleportToHomebind();
                    break;
                case TELEPORT_LOCATION_BG_ENTRY_POINT:
                    plr->TeleportToBGEntryPoint();
                    break;
                default:
                    break;
            }
            // just in case, remove the player from the list explicitly here as well to prevent a possible infinite loop
            // note that this remove is not needed if the code works well in other places
            plr->GetMapRef().unlink();
        }
    }
}

/**
 * @brief Sets or updates weather for a zone on the map.
 *
 * @param zoneId The zone receiving the weather update.
 * @param type The weather type to apply.
 * @param grade The weather intensity.
 * @param permanently True to persist the new weather state.
 */
void Map::SetWeather(uint32 zoneId, WeatherType type, float grade, bool permanently)
{
    Weather* wth = m_weatherSystem->FindOrCreateWeather(zoneId);
    wth->SetWeather(WeatherType(type), grade, this, permanently);
}

template void Map::Add(Corpse*);
template void Map::Add(Creature*);
template void Map::Add(GameObject*);
template void Map::Add(DynamicObject*);

template void Map::Remove(Corpse*, bool);
template void Map::Remove(Creature*, bool);
template void Map::Remove(GameObject*, bool);
template void Map::Remove(DynamicObject*, bool);

/* ******* World Maps ******* */

WorldPersistentState* WorldMap::GetPersistanceState() const
{
    return (WorldPersistentState*)Map::GetPersistentState();
}

/* ******* Dungeon Instance Maps ******* */

DungeonMap::DungeonMap(uint32 id, time_t expiry, uint32 InstanceId)
    : Map(id, expiry, InstanceId),
    m_resetAfterUnload(false), m_unloadWhenEmpty(false)
{
    MANGOS_ASSERT(i_mapEntry->IsDungeon());

    // lets initialize visibility distance for dungeons
    DungeonMap::InitVisibilityDistance();

    // the timer is started by default, and stopped when the first player joins
    // this make sure it gets unloaded if for some reason no player joins
    m_unloadTimer = std::max(sWorld.getConfig(CONFIG_UINT32_INSTANCE_UNLOAD_DELAY), (uint32)MIN_UNLOAD_DELAY);
}

DungeonMap::~DungeonMap()
{
}

/**
 * @brief Initializes dungeon visibility distance values.
 */
void DungeonMap::InitVisibilityDistance()
{
    // init visibility distance for instances
    m_VisibleDistance = World::GetMaxVisibleDistanceInInstances();
}

/**
 * Do map specific checks and add the player to the map if successful.
 */
bool DungeonMap::Add(Player* player, InitialWorldEntryHook* initialEntry)
{
    // TODO: Not sure about checking player level: already done in HandleAreaTriggerOpcode
    // GMs still can teleport player in instance.
    // Is it needed?

    if (!CanEnter(player))
    {
        return false;
    }

    // check for existing instance binds
    InstancePlayerBind* playerBind = player->GetBoundInstance(GetId());
    if (playerBind && playerBind->perm)
    {
        // can not enter other instances if bound permanently
        if (playerBind->state != GetPersistanceState())
        {
            sLog.outError("InstanceMap::Add: player %s(%d) is permanently bound to instance %d,%d,%d,%d,%d but he is being put in instance %d,%d,%d,%d,%d",
                player->GetName(), player->GetGUIDLow(), playerBind->state->GetMapId(),
                playerBind->state->GetInstanceId(),
                playerBind->state->GetPlayerCount(), playerBind->state->GetGroupCount(),
                playerBind->state->CanReset(),
                GetPersistanceState()->GetMapId(), GetPersistanceState()->GetInstanceId(),
                GetPersistanceState()->GetPlayerCount(),
                GetPersistanceState()->GetGroupCount(), GetPersistanceState()->CanReset());
            MANGOS_ASSERT(false);
        }
    }
    else
    {
        Group* pGroup = player->GetGroup();
        if (pGroup)
        {
            // solo saves should be reset when entering a group
            InstanceGroupBind* groupBind = pGroup->GetBoundInstance(GetId());
            if (playerBind)
            {
                sLog.outError("InstanceMap::Add: %s is being put in instance %d,%d,%d,%d,%d but he is in group (Id: %d) and is bound to instance %d,%d,%d,%d,%d!",
                    player->GetObjectGuid().GetString().c_str(), playerBind->state->GetMapId(), playerBind->state->GetInstanceId(),
                    playerBind->state->GetPlayerCount(), playerBind->state->GetGroupCount(),
                    playerBind->state->CanReset(), pGroup->GetId(),
                    playerBind->state->GetMapId(), playerBind->state->GetInstanceId(),
                    playerBind->state->GetPlayerCount(), playerBind->state->GetGroupCount(), playerBind->state->CanReset());

                if (groupBind)
                {
                    sLog.outError("InstanceMap::Add: the group (Id: %d) is bound to instance %d,%d,%d,%d,%d",
                        pGroup->GetId(),
                        groupBind->state->GetMapId(), groupBind->state->GetInstanceId(),
                        groupBind->state->GetPlayerCount(), groupBind->state->GetGroupCount(), groupBind->state->CanReset());
                }

                // no reason crash if we can fix state
                player->UnbindInstance(GetId());
            }

            // bind to the group or keep using the group save
            if (!groupBind)
            {
                pGroup->BindToInstance(GetPersistanceState(), false);
            }
            else
            {
                // can not jump to a different instance without resetting it
                if (groupBind->state != GetPersistentState())
                {
                    sLog.outError("InstanceMap::Add: %s is being put in instance %d,%d but he is in group (Id: %d) which is bound to instance %d,%d!",
                        player->GetObjectGuid().GetString().c_str(), GetPersistentState()->GetMapId(),
                        GetPersistentState()->GetInstanceId(),
                        pGroup->GetId(), groupBind->state->GetMapId(),
                        groupBind->state->GetInstanceId());

                    sLog.outError("MapSave players: %d, group count: %d",
                        GetPersistanceState()->GetPlayerCount(), GetPersistanceState()->GetGroupCount());

                    if (groupBind->state)
                    {
                        sLog.outError("GroupBind save players: %d, group count: %d", groupBind->state->GetPlayerCount(), groupBind->state->GetGroupCount());
                    }
                    else
                    {
                        sLog.outError("GroupBind save NULL");
                    }
                    MANGOS_ASSERT(false);
                }
                // if the group/leader is permanently bound to the instance
                // players also become permanently bound when they enter
                if (groupBind->perm)
                {
                    WorldPacket data(SMSG_INSTANCE_SAVE_CREATED, 4);
                    data << uint32(0);
                    player->GetSession()->SendPacket(&data);
                    player->BindToInstance(GetPersistanceState(), true);
                }
            }
        }
        else
        {
            // set up a solo bind or continue using it
            if (!playerBind)
            {
                player->BindToInstance(GetPersistanceState(), false);
            }
            else
                // can not jump to a different instance without resetting it
            {
                MANGOS_ASSERT(playerBind->state == GetPersistentState());
            }
        }
    }

    // for normal instances cancel the reset schedule when the
    // first player enters (no players yet)
    SetResetSchedule(false);

    DETAIL_LOG("MAP: Player '%s' is entering instance '%u' of map '%s'", player->GetName(), GetInstanceId(), GetMapName());
    // initialize unload state
    m_unloadTimer = 0;
    m_resetAfterUnload = false;
    m_unloadWhenEmpty = false;

    // this will acquire the same mutex so it can not be in the previous block
    Map::Add(player, initialEntry);

    return true;
}

/**
 * @brief Updates the dungeon map for one tick.
 *
 * @param t_diff The elapsed update time in milliseconds.
 */
void DungeonMap::Update(const uint32& t_diff)
{
    Map::Update(t_diff);
}

/**
 * @brief Removes a player from the dungeon map and arms unload scheduling when appropriate.
 *
 * @param player The player leaving the dungeon.
 * @param remove True to fully delete the player object after cleanup.
 */
void DungeonMap::Remove(Player* player, bool remove)
{
    DETAIL_LOG("MAP: Removing player '%s' from instance '%u' of map '%s' before relocating to other map", player->GetName(), GetInstanceId(), GetMapName());

    // if last player set unload timer
    if (!m_unloadTimer && m_mapRefManager.getSize() == 1)
    {
        m_unloadTimer = m_unloadWhenEmpty ? MIN_UNLOAD_DELAY : std::max(sWorld.getConfig(CONFIG_UINT32_INSTANCE_UNLOAD_DELAY), (uint32)MIN_UNLOAD_DELAY);
    }

    Map::Remove(player, remove);

    // for normal instances schedule the reset after all players have left
    SetResetSchedule(true);
}

/**
 * Returns true if there are no players in the instance
 */

/**
 * @brief Resets the dungeon now or after players leave depending on occupancy and reset mode.
 *
 * @param method The reset mode being applied.
 * @return true if the instance currently has no players; otherwise false.
 */
bool DungeonMap::Reset(InstanceResetMethod method)
{
    // note: since the map may not be loaded when the instance needs to be reset
    // the instance must be deleted from the DB by InstanceSaveManager

    if (HavePlayers())
    {
        if (method == INSTANCE_RESET_ALL)
        {
            // notify the players to leave the instance so it can be reset
            for (MapRefManager::iterator itr = m_mapRefManager.begin(); itr != m_mapRefManager.end(); ++itr)
            {
                itr->getSource()->SendResetFailedNotify(GetId());
            }
        }
        else
        {
            if (method == INSTANCE_RESET_GLOBAL)
            {
                // set the homebind timer for players inside (1 minute)
                for (MapRefManager::iterator itr = m_mapRefManager.begin(); itr != m_mapRefManager.end(); ++itr)
                {
                    itr->getSource()->m_InstanceValid = false;
                }
            }

            // the unload timer is not started
            // instead the map will unload immediately after the players have left
            m_unloadWhenEmpty = true;
            m_resetAfterUnload = true;
        }
    }
    else
    {
        // unloaded at next update
        m_unloadTimer = MIN_UNLOAD_DELAY;
        m_resetAfterUnload = true;
    }

    return m_mapRefManager.isEmpty();
}

/**
 * @brief Permanently binds all players currently inside the dungeon to its persistent state.
 *
 * @param player A player whose group context is used when binding the group.
 */
void DungeonMap::PermBindAllPlayers(Player* player)
{
    Group* group = player->GetGroup();
    // group members outside the instance group don't get bound
    for (MapRefManager::iterator itr = m_mapRefManager.begin(); itr != m_mapRefManager.end(); ++itr)
    {
        Player* plr = itr->getSource();
        // players inside an instance can not be bound to other instances
        // some players may already be permanently bound, in this case nothing happens
        InstancePlayerBind* bind = plr->GetBoundInstance(GetId());
        if (!bind || !bind->perm)
        {
            plr->BindToInstance(GetPersistanceState(), true);
            WorldPacket data(SMSG_INSTANCE_SAVE_CREATED, 4);
            data << uint32(0);
            plr->GetSession()->SendPacket(&data);
        }

        // if the leader is not in the instance the group will not get a perm bind
        if (group && group->GetLeaderGuid() == plr->GetObjectGuid())
        {
            group->BindToInstance(GetPersistanceState(), true);
        }
    }
}

/**
 * @brief Teleports players out, clears respawn data if needed, and unloads all dungeon grids.
 *
 * @param pForce True to force unloading regardless of active objects.
 */
void DungeonMap::UnloadAll(bool pForce)
{
    TeleportAllPlayersTo(TELEPORT_LOCATION_HOMEBIND);

    if (m_resetAfterUnload == true)
    {
        GetPersistanceState()->DeleteRespawnTimes();
    }

    Map::UnloadAll(pForce);
}

/**
 * @brief Sends impending reset warnings to all players in the dungeon.
 *
 * @param timeLeft The remaining time before reset, in seconds.
 */
void DungeonMap::SendResetWarnings(uint32 timeLeft) const
{
    for (MapRefManager::const_iterator itr = m_mapRefManager.begin(); itr != m_mapRefManager.end(); ++itr)
    {
        itr->getSource()->SendInstanceResetWarning(GetId(), timeLeft);
    }
}

/**
 * @brief Enables or disables scheduled reset handling for normal dungeons.
 *
 * @param on True to schedule the reset; false to cancel it.
 */
void DungeonMap::SetResetSchedule(bool on)
{
    // only for normal instances
    // the reset time is only scheduled when there are no payers inside
    // it is assumed that the reset time will rarely (if ever) change while the reset is scheduled
    if (!HavePlayers() && !IsRaid())
    {
        sMapPersistentStateMgr.GetScheduler().ScheduleReset(on, GetPersistanceState()->GetResetTime(), DungeonResetEvent(RESET_EVENT_NORMAL_DUNGEON, GetId(), GetInstanceId()));
    }
}

/**
 * @brief Returns the maximum player capacity defined for the dungeon instance.
 *
 * @return uint32 The configured player limit, or zero if no template exists.
 */
uint32 DungeonMap::GetMaxPlayers() const
{
    InstanceTemplate const* iTemplate = ObjectMgr::GetInstanceTemplate(GetId());
    if (!iTemplate)
    {
        return 0;
    }
    return iTemplate->maxPlayers;
}

/**
 * @brief Returns the persistent state object for the dungeon instance.
 *
 * @return DungeonPersistentState* The dungeon persistent state.
 */
DungeonPersistentState* DungeonMap::GetPersistanceState() const
{
    return (DungeonPersistentState*)Map::GetPersistentState();
}

/* ******* Battleground Instance Maps ******* */

BattleGroundMap::BattleGroundMap(uint32 id, time_t expiry, uint32 InstanceId)
    : Map(id, expiry, InstanceId)
{
    // lets initialize visibility distance for BG/Arenas
    BattleGroundMap::InitVisibilityDistance();
}

BattleGroundMap::~BattleGroundMap()
{
}

/**
 * @brief Updates the battleground map and its battleground logic for one tick.
 *
 * @param diff The elapsed update time in milliseconds.
 */
void BattleGroundMap::Update(const uint32& diff)
{
    Map::Update(diff);

    GetBG()->Update(diff);
}

/**
 * @brief Returns the persistent state object for the battleground instance.
 *
 * @return BattleGroundPersistentState* The battleground persistent state.
 */
BattleGroundPersistentState* BattleGroundMap::GetPersistanceState() const
{
    return (BattleGroundPersistentState*)Map::GetPersistentState();
}

/**
 * @brief Initializes battleground and arena visibility distance values.
 */
void BattleGroundMap::InitVisibilityDistance()
{
    // init visibility distance for BG/Arenas
    m_VisibleDistance = World::GetMaxVisibleDistanceInBGArenas();
}

/**
 * @brief Checks whether a player is allowed to enter the battleground instance.
 *
 * @param player The player attempting to enter.
 * @return true if the player belongs to this battleground instance; otherwise false.
 */
bool BattleGroundMap::CanEnter(Player* player)
{
    if (!Map::CanEnter(player))
    {
        return false;
    }

    if (player->GetBattleGroundId() != GetInstanceId())
    {
        return false;
    }

    // player number limit is checked in bgmgr, no need to do it here
    return true;
}

/**
 * @brief Adds a player to the battleground map after validating entry.
 *
 * @param player The player entering the battleground.
 * @return true if the player was added; otherwise false.
 */
bool BattleGroundMap::Add(Player* player, InitialWorldEntryHook* initialEntry)
{
    if (!CanEnter(player))
    {
        return false;
    }

    // reset instance validity, battleground maps do not homebind
    player->m_InstanceValid = true;

    return Map::Add(player, initialEntry);
}

/**
 * @brief Removes a player from the battleground map.
 *
 * @param player The player leaving the battleground.
 * @param remove True to fully delete the player object after cleanup.
 */
void BattleGroundMap::Remove(Player* player, bool remove)
{
    DETAIL_LOG("MAP: Removing player '%s' from bg '%u' of map '%s' before relocating to other map", player->GetName(), GetInstanceId(), GetMapName());
    Map::Remove(player, remove);
}

/**
 * @brief Starts the battleground unload timer.
 */
void BattleGroundMap::SetUnload()
{
    m_unloadTimer = MIN_UNLOAD_DELAY;
}

/**
 * @brief Teleports players to their battleground entry point and unloads all battleground grids.
 *
 * @param pForce True to force unloading regardless of active objects.
 */
void BattleGroundMap::UnloadAll(bool pForce)
{
    TeleportAllPlayersTo(TELEPORT_LOCATION_BG_ENTRY_POINT);

    Map::UnloadAll(pForce);
}

/**
 * @brief Checks whether a player can enter this map instance.
 *
 * @param player The player attempting to enter.
 * @return true if entry is allowed; otherwise false.
 */
bool Map::CanEnter(Player* player)
{
    if (player->GetMapRef().getTarget() == this)
    {
        if (player->GetTransport())
        {
            return true;
        }
        else
        {
            sLog.outError("Map::CanEnter -%s already in map!", player->GetGuidStr().c_str());
            MANGOS_ASSERT(false);
            return false;
        }
    }

    return true;
}

/// Put scripts in the execution queue

/**
 * @brief Queues all steps of a database script chain for later execution.
 *
 * @param type The script table type.
 * @param id The script chain identifier.
 * @param source The source object used by the script.
 * @param target The optional target object used by the script.
 * @param execParams Flags controlling uniqueness checks for queued scripts.
 * @return true if the script chain exists and was queued or intentionally skipped as duplicate.
 */
bool Map::ScriptsStart(DBScriptType type, uint32 id, Object* source, Object* target, ScriptExecutionParam execParams /*=SCRIPT_EXEC_PARAM_UNIQUE_BY_SOURCE_TARGET*/)
{
    MANGOS_ASSERT(source);

    ///- Find the script chain map
    ScriptChainMap const *scm = sScriptMgr.GetScriptChainMap(type);
    if (!scm)
    {
        return false;
    }

    ScriptChainMap::const_iterator s = scm->find(id);
    if (s == scm->end())
    {
        return false;
    }

    // prepare static data
    ObjectGuid sourceGuid = source->GetObjectGuid();
    ObjectGuid targetGuid = target ? target->GetObjectGuid() : ObjectGuid();
    ObjectGuid ownerGuid  = source->isType(TYPEMASK_ITEM) ? ((Item*)source)->GetOwnerGuid() : ObjectGuid();

    if (execParams)                                         // Check if the execution should be uniquely
    {
        for (ScriptScheduleMap::const_iterator searchItr = m_scriptSchedule.begin(); searchItr != m_scriptSchedule.end(); ++searchItr)
        {
            if (searchItr->second.IsSameScript(type, id,
                (execParams & SCRIPT_EXEC_PARAM_UNIQUE_BY_SOURCE) ? sourceGuid : ObjectGuid(),
                (execParams & SCRIPT_EXEC_PARAM_UNIQUE_BY_TARGET) ? targetGuid : ObjectGuid(), ownerGuid))
            {
                DEBUG_FILTER_LOG(LOG_FILTER_DB_SCRIPTS, "DB-SCRIPTS: Process table `dbscripts [type=%d]` id %u. Skip script as script already started for source %s, target %s - ScriptsStartParams %u", type, id, sourceGuid.GetString().c_str(), targetGuid.GetString().c_str(), execParams);
                return true;
            }
        }
    }

    ///- Schedule script execution for all scripts in the script map
    ScriptChain const* s2 = &(s->second);
    for (ScriptChain::const_iterator iter = s2->begin(); iter != s2->end(); ++iter)
    {
        ScriptAction sa(type, this, sourceGuid, targetGuid, ownerGuid, &(*iter));

        m_scriptSchedule.insert(ScriptScheduleMap::value_type(time_t(sWorld.GetGameTime() + iter->delay), sa));

        sScriptMgr.IncreaseScheduledScriptsCount();
    }

    return true;
}

/**
 * @brief Queues an internally generated script command for delayed execution.
 *
 * @param script The script command data to execute.
 * @param delay The execution delay in seconds.
 * @param source The source object associated with the command.
 * @param target The optional target object associated with the command.
 */
void Map::ScriptCommandStart(ScriptInfo const& script, uint32 delay, Object* source, Object* target)
{
    // NOTE: script record _must_ exist until command executed

    // prepare static data
    ObjectGuid sourceGuid = source->GetObjectGuid();
    ObjectGuid targetGuid = target ? target->GetObjectGuid() : ObjectGuid();
    ObjectGuid ownerGuid  = source->isType(TYPEMASK_ITEM) ? ((Item*)source)->GetOwnerGuid() : ObjectGuid();

    ScriptAction sa(DBS_INTERNAL, this, sourceGuid, targetGuid, ownerGuid, &script);

    m_scriptSchedule.insert(ScriptScheduleMap::value_type(time_t(sWorld.GetGameTime() + delay), sa));

    sScriptMgr.IncreaseScheduledScriptsCount();
}

/// Process queued scripts

/**
 * @brief Processes queued scripts whose scheduled execution time has arrived.
 */
void Map::ScriptsProcess()
{
    if (m_scriptSchedule.empty())
    {
        return;
    }

    ///- Process overdue queued scripts
    ScriptScheduleMap::iterator iter = m_scriptSchedule.begin();
    // ok as multimap is a *sorted* associative container
    while (!m_scriptSchedule.empty() && (iter->first <= sWorld.GetGameTime()))
    {
        if (iter->second.HandleScriptStep())
        {
            // Terminate following script steps of this script
            DBScriptType type = iter->second.GetType();
            uint32 id = iter->second.GetId();
            ObjectGuid sourceGuid = iter->second.GetSourceGuid();
            ObjectGuid targetGuid = iter->second.GetTargetGuid();
            ObjectGuid ownerGuid = iter->second.GetOwnerGuid();

            for (ScriptScheduleMap::iterator rmItr = m_scriptSchedule.begin(); rmItr != m_scriptSchedule.end();)
            {
                if (rmItr->second.IsSameScript(type, id, sourceGuid, targetGuid, ownerGuid))
                {
                    m_scriptSchedule.erase(rmItr++);
                    sScriptMgr.DecreaseScheduledScriptCount();
                }
                else
                {
                    ++rmItr;
                }
            }
        }
        else
        {
            m_scriptSchedule.erase(iter);

            sScriptMgr.DecreaseScheduledScriptCount();
        }
        iter = m_scriptSchedule.begin();
    }
}

/**
 * Function return player that in world at CURRENT map
 *
 * Note: This is function preferred if you sure that need player only placed at specific map
 *       This is not true for some spell cast targeting and most packet handlers
 *
 * @param guid must be player guid (HIGHGUID_PLAYER)
 */
Player* Map::GetPlayer(ObjectGuid guid)
{
    Player* plr = sPlayerRegistry.Find(guid);         // return only in world players
    return plr && plr->GetMap() == this ? plr : NULL;
}

/**
 * Function return creature (non-pet and then most summoned by spell creatures) that in world at CURRENT map
 *
 * @param guid must be creature guid (HIGHGUID_UNIT)
 */
Creature* Map::GetCreature(ObjectGuid guid)
{
    return m_objectsStore.find<Creature>(guid, (Creature*)NULL);
}

/**
 * Function return pet that in world at CURRENT map
 *
 * @param guid must be pet guid (HIGHGUID_PET)
 */
Pet* Map::GetPet(ObjectGuid guid)
{
    return m_objectsStore.find<Pet>(guid, (Pet*)NULL);
}

/**
 * Function return corpse that at CURRENT map
 *
 * Note: corpse can be NOT IN WORLD, so can't be used corpse->GetMap() without pre-check corpse->isInWorld()
 *
 * @param guid must be corpse guid (HIGHGUID_CORPSE)
 */
Corpse* Map::GetCorpse(ObjectGuid guid)
{
    Corpse* ret = sCorpseManager.FindInMap(guid, GetId());
    return ret && ret->GetInstanceId() == GetInstanceId() ? ret : NULL;
}

/**
 * Function return non-player unit object that in world at CURRENT map, so creature, or pet
 *
 * @param guid must be non-player unit guid (HIGHGUID_PET HIGHGUID_UNIT)
 */
Creature* Map::GetAnyTypeCreature(ObjectGuid guid)
{
    switch (guid.GetHigh())
    {
        case HIGHGUID_UNIT:         return GetCreature(guid);
        case HIGHGUID_PET:          return GetPet(guid);
        default:                    break;
    }

    return NULL;
}

/**
 * Function return gameobject that in world at CURRENT map
 *
 * @param guid must be gameobject guid (HIGHGUID_GAMEOBJECT)
 */
GameObject* Map::GetGameObject(ObjectGuid guid)
{
    return m_objectsStore.find<GameObject>(guid, (GameObject*)NULL);
}

/**
 * Function return dynamic object that in world at CURRENT map
 *
 * @param guid must be dynamic object guid (HIGHGUID_DYNAMICOBJECT)
 */
DynamicObject* Map::GetDynamicObject(ObjectGuid guid)
{
    return m_objectsStore.find<DynamicObject>(guid, (DynamicObject*)NULL);
}

/**
 * Function return unit in world at CURRENT map
 *
 * Note: in case player guid not always expected need player at current map only.
 *       For example in spell casting can be expected any in world player targeting in some cases
 *
 * @param guid must be unit guid (HIGHGUID_PLAYER HIGHGUID_PET HIGHGUID_UNIT)
 */
Unit* Map::GetUnit(ObjectGuid guid)
{
    if (guid.IsPlayer())
    {
        return GetPlayer(guid);
    }

    return GetAnyTypeCreature(guid);
}

/**
 * Function return world object in world at CURRENT map, so any except transports
 */
WorldObject* Map::GetWorldObject(ObjectGuid guid)
{
    switch (guid.GetHigh())
    {
        case HIGHGUID_PLAYER:       return GetPlayer(guid);
        case HIGHGUID_GAMEOBJECT:   return GetGameObject(guid);
        case HIGHGUID_UNIT:         return GetCreature(guid);
        case HIGHGUID_PET:          return GetPet(guid);
        case HIGHGUID_DYNAMICOBJECT: return GetDynamicObject(guid);
        case HIGHGUID_CORPSE:
        {
            // corpse special case, it can be not in world
            Corpse* corpse = GetCorpse(guid);
            return corpse && corpse->IsInWorld() ? corpse : NULL;
        }
        case HIGHGUID_MO_TRANSPORT:
        case HIGHGUID_TRANSPORT:
        default:                    break;
    }

    return NULL;
}

/**
 * @brief Builds and sends pending object update packets to affected players.
 */
void Map::SendObjectUpdates()
{
    UpdateDataMapType update_players;

    while (!i_objectsToClientUpdate.empty())
    {
        Object* obj = *i_objectsToClientUpdate.begin();
        i_objectsToClientUpdate.erase(i_objectsToClientUpdate.begin());
        obj->BuildUpdateData(update_players);
    }

    WorldPacket packet;                                     // here we allocate a std::vector with a size of 0x10000
    for (UpdateDataMapType::iterator iter = update_players.begin(); iter != update_players.end(); ++iter)
    {
#ifdef ENABLE_PLAYERBOTS
        // Don't waste CPU building packets for bots - they have no network client
        if (iter->first->GetPlayerbotAI())
        {
            continue;
        }
#endif
        iter->second.BuildPacket(&packet);
        iter->first->GetSession()->SendPacket(&packet);
        packet.clear();                                     // clean the string
    }
}

/**
 * @brief Generates a new map-local low GUID for the requested object type.
 *
 * @param guidhigh The high-guid category to allocate for.
 * @return uint32 The generated low GUID value.
 */
uint32 Map::GenerateLocalLowGuid(HighGuid guidhigh)
{
    // TODO: for map local guid counters possible force reload map instead shutdown server at guid counter overflow
    switch (guidhigh)
    {
        case HIGHGUID_UNIT:
            return m_CreatureGuids.Generate();
        case HIGHGUID_GAMEOBJECT:
            return m_GameObjectGuids.Generate();
        case HIGHGUID_DYNAMICOBJECT:
            return m_DynObjectGuids.Generate();
        case HIGHGUID_PET:
            return m_PetGuids.Generate();
        default:
            MANGOS_ASSERT(false);
            return 0;
    }
}

/**
 * Helper structure for building static chat information
 *
 */
class StaticMonsterChatBuilder
{
    public:
        StaticMonsterChatBuilder(CreatureInfo const* cInfo, ChatMsg msgtype, int32 textId, Language language, Unit const* target, uint32 senderLowGuid = 0)
            : i_cInfo(cInfo), i_msgtype(msgtype), i_textId(textId), i_language(language), i_target(target)
        {
            // 0 lowguid not used in core, but accepted fine in this case by client
            i_senderGuid = i_cInfo->GetObjectGuid(senderLowGuid);
        }
        void operator()(WorldPacket& data, int32 loc_idx)
        {
            char const* text = sObjectMgr.GetMangosString(i_textId, loc_idx);

            char const* nameForLocale = i_cInfo->Name;
            sObjectMgr.GetCreatureLocaleStrings(i_cInfo->Entry, loc_idx, &nameForLocale);

            ChatHandler::BuildChatPacket(data, i_msgtype, text, i_language, CHAT_TAG_NONE, i_senderGuid, nameForLocale, i_target ? i_target->GetObjectGuid() : ObjectGuid(),
                i_target ? i_target->GetNameForLocaleIdx(loc_idx) : "");
        }

    private:
        ObjectGuid i_senderGuid;
        CreatureInfo const* i_cInfo;
        ChatMsg i_msgtype;
        int32 i_textId;
        Language i_language;
        Unit const* i_target;
};

/**
 * Function simulates yell of creature
 *
 * @param guid must be creature guid of whom to Simulate the yell, non-creature guids not supported at this moment
 * @param textId Id of the simulated text
 * @param language language of the text
 * @param target, can be NULL
 */
void Map::MonsterYellToMap(ObjectGuid guid, int32 textId, Language language, Unit const* target) const
{
    if (guid.IsAnyTypeCreature())
    {
        CreatureInfo const* cInfo = ObjectMgr::GetCreatureTemplate(guid.GetEntry());
        if (!cInfo)
        {
            sLog.outError("Map::MonsterYellToMap: Called for nonexistent creature entry in guid: %s", guid.GetString().c_str());
            return;
        }

        MonsterYellToMap(cInfo, textId, language, target, guid.GetCounter());
    }
    else
    {
        sLog.outError("Map::MonsterYellToMap: Called for non creature guid: %s", guid.GetString().c_str());
        return;
    }
}

/**
 * Function simulates yell of creature
 *
 * @param cinfo must be entry of Creature of whom to Simulate the yell
 * @param textId Id of the simulated text
 * @param language language of the text
 * @param target, can be NULL
 * @param senderLowGuid provide way proper show yell for near spawned creature with known lowguid,
 *        0 accepted by client else if this not important
 */
void Map::MonsterYellToMap(CreatureInfo const* cinfo, int32 textId, Language language, Unit const* target, uint32 senderLowGuid /*= 0*/) const
{
    StaticMonsterChatBuilder say_build(cinfo, CHAT_MSG_MONSTER_YELL, textId, language, target, senderLowGuid);
    MaNGOS::LocalizedPacketDo<StaticMonsterChatBuilder> say_do(say_build);

    Map::PlayerList const& pList = GetPlayers();
    for (PlayerList::const_iterator itr = pList.begin(); itr != pList.end(); ++itr)
    {
        say_do(itr->getSource());
    }
}

/**
 * Function to play sound to all players in map
 *
 * @param soundId Played Sound
 * @param zoneId Id of the Zone to which the sound should be restricted
 */
void Map::PlayDirectSoundToMap(uint32 soundId, uint32 zoneId /*=0*/) const
{
    WorldPacket data(SMSG_PLAY_SOUND, 4);
    data << uint32(soundId);

    Map::PlayerList const& pList = GetPlayers();
    for (PlayerList::const_iterator itr = pList.begin(); itr != pList.end(); ++itr)
    {
        if (!zoneId || itr->getSource()->GetTerrain()->GetZoneId(itr->getSource()->Where().X(), itr->getSource()->Where().Y(), itr->getSource()->Where().Z()) == zoneId)
        {
            itr->getSource()->SendDirectMessage(&data);
        }
    }
}

/**
 * Function to check if a point is in line of sight from an other point
 */
bool Map::IsInLineOfSight(float srcX, float srcY, float srcZ, float destX, float destY, float destZ) const
{
    return m_TerrainData->IsInLineOfSight(srcX, srcY, srcZ, destX, destY, destZ)
           && m_dyn_tree.IsInLineOfSight(srcX, srcY, srcZ, destX, destY, destZ, PHASE_ANY);
}

/**
 * get the hit position and return true if we hit something (in this case the dest position will hold the hit-position)
 * otherwise the result pos will be the dest pos
 */
bool Map::GetHitPosition(float srcX, float srcY, float srcZ, float& destX, float& destY, float& destZ, float modifyDist) const
{
    // Both worlds answer with the FRACTION of the segment at which they were hit rather
    // than with a point, so they can be asked over the SAME segment and only the nearer
    // answer resolved into a position -- and pulled back by modifyDist exactly once.
    //
    // Not the other way round: bounding the dynamic sweep by the static hit, as this
    // used to, hides every game object standing in the last modifyDist of the ray,
    // because the static hit handed over had already been pulled back.
    const float staticFrac = m_TerrainData->NearestHitFraction(srcX, srcY, srcZ, destX, destY, destZ);
    const float dynFrac = m_dyn_tree.NearestHitFraction(srcX, srcY, srcZ, destX, destY, destZ, PHASE_ANY);
    const float frac = std::min(staticFrac, dynFrac);
    bool result0 = (frac <= 1.0f);
    if (result0)
    {
        const float dx = destX - srcX, dy = destY - srcY, dz = destZ - srcZ;
        const float len = sqrt(dx * dx + dy * dy + dz * dz);
        // Stop modifyDist short of the surface, and never past the origin.
        float travel = frac * len - modifyDist;
        if (travel < 0.0f)
        {
            travel = 0.0f;
        }
        const float t = (len > 0.0f) ? (travel / len) : 0.0f;
        destX = srcX + dx * t;
        destY = srcY + dy * t;
        destZ = srcZ + dz * t;
    }
    return result0;
}

world::terrain::Column Map::ColumnAt(float x, float y, float zTop, float zBottom) const
{
    return m_TerrainData->ColumnAt(x, y, zTop, zBottom, &m_dyn_tree, PHASE_ANY);
}

// Find a height within a reasonable range of the provided Z. May fail, and the
// caller has to handle that.
bool Map::GetHeightInRange(float x, float y, float& z, float maxSearchDist /*= 4.0f*/) const
{
    const auto floor = FloorNear(x, y, z, maxSearchDist);
    if (!floor)
    {
        return false;
    }
    z = *floor;
    return true;
}

std::optional<float> Map::Floor(float x, float y, float z) const
{
    return ColumnAt(x, y, z + FLOOR_BURIED_LIFT, z - FLOOR_SEARCH_DOWN)
           .Floor(z, FLOOR_SEARCH_UP);
}

std::optional<float> Map::FloorNear(float x, float y, float z,
                                    float maxSearchDist /*= 4.0f*/) const
{
    const auto floor = Floor(x, y, z);
    if (!floor || fabs(z - *floor) > maxSearchDist)
    {
        return std::nullopt;
    }
    return floor;
}

/// The one place the INVALID_HEIGHT sentinel is still written. Everything above this
/// line gets an optional and cannot mistake "no floor" for a height of -100000.
float Map::GetHeight(float x, float y, float z) const
{
    const auto floor = Floor(x, y, z);
    return floor ? *floor : INVALID_HEIGHT;
}

/**
 * @brief Inserts a game object collision model into the dynamic tree.
 *
 * @param mdl The model to insert.
 */
void Map::InsertGameObjectModel(const GameObjectModel& mdl)
{
    m_dyn_tree.Insert(const_cast<GameObjectModel&>(mdl));
}

/**
 * @brief Removes a game object collision model from the dynamic tree.
 *
 * @param mdl The model to remove.
 */
void Map::RemoveGameObjectModel(const GameObjectModel& mdl)
{
    m_dyn_tree.Remove(const_cast<GameObjectModel&>(mdl));
}

/**
 * @brief Checks whether a game object collision model is present in the dynamic tree.
 *
 * @param mdl The model to test.
 * @return true if the model is currently tracked; otherwise false.
 */
bool Map::ContainsGameObjectModel(const GameObjectModel& mdl) const
{
    return m_dyn_tree.Contains(mdl);
}

/// Re-files a body whose world box changed. The POSE is set here and the index only
/// re-files: a spatial index has no business reading a game object.
void Map::RefreshGameObjectModel(GameObjectModel& mdl)
{
    mdl.UpdatePose();
    m_dyn_tree.Refresh(mdl);
}

// This will generate a random point to all directions in water for the provided point in radius range.
bool Map::GetRandomPointUnderWater(float& x, float& y, float& z, float radius, GridMapLiquidData& liquid_status)
{
    const float angle = rand_norm_f() * (M_PI_F * 2.0f);
    const float range = rand_norm_f() * radius;

    float i_x = x + range * cos(angle);
    float i_y = y + range * sin(angle);

    // get real ground of new point
    // the code consider cylinder instead of sphere for possible z
    float ground = GetHeight(i_x, i_y, z);
    if (ground > INVALID_HEIGHT) // GetHeight can fail
    {
        float min_z = z - 0.7f * radius; // 0.7 to have a bit a "flat" cylinder, TODO which value looks nicest
        if (min_z < ground)
        {
            min_z = ground + 0.5f; // Get some space to prevent under map
        }

        float liquidLevel = liquid_status.level - 2.0f; // just to make the generated point is in water and not on surface or a bit above

        // if not enough space to fit the creature better is to return from here
        if (min_z > liquidLevel)
        {
            return false;
        }

        float max_z = std::max(z + 0.7f * radius, min_z);
        max_z = std::min(max_z, liquidLevel);
        x = i_x;
        y = i_y;
        z = min_z + rand_norm_f() * (max_z - min_z);
        return true;
    }
    return false;
}

// This will generate a random point to all directions in air for the provided point in radius range.
bool Map::GetRandomPointInTheAir(float& x, float& y, float& z, float radius)
{
    const float angle = rand_norm_f() * (M_PI_F * 2.0f);
    const float range = rand_norm_f() * radius;

    float i_x = x + range * cos(angle);
    float i_y = y + range * sin(angle);

    // get real ground of new point
    // the code consider cylinder instead of sphere for possible z
    float ground = GetHeight(i_x, i_y, z);
    if (ground > INVALID_HEIGHT) // GetHeight can fail
    {
        float min_z = z - 0.7f * radius; // 0.7 to have a bit a "flat" cylinder, TODO which value looks nicest
        if (min_z < ground)
        {
            min_z = ground + 2.5f; // Get some space to prevent landing
        }
        float max_z = std::max(z + 0.7f * radius, min_z);
        x = i_x;
        y = i_y;
        z = min_z + rand_norm_f() * (max_z - min_z);
        return true;
    }
    return false;
}

// supposed to be used for not big radius, usually less than 20.0f
bool Map::GetReachableRandomPointOnGround(float& x, float& y, float& z, float radius)
{
    // Generate a random range and direction for the new point
    const float angle = rand_norm_f() * (M_PI_F * 2.0f);
    const float range = rand_norm_f() * radius;

    float i_x = x + range * cos(angle);
    float i_y = y + range * sin(angle);
    float i_z = z + 1.0f;

    GetHitPosition(x, y, z + 1.0f, i_x, i_y, i_z, -0.5f);
    i_z = z; // reset i_z to z value to avoid too much difference from original point before GetHeightInRange
    if (!GetHeightInRange(i_x, i_y, i_z)) // GetHeight can fail
    {
        return false;
    }

    // here we have a valid position but the point can have a big Z in some case
    // next code will check angle from 2 points of view: x-axis and y-axis movement
    //        c
    //       /|
    //      / |
    //    b/__|a

    // project vector to get only positive value
    float ac = fabs(z - i_z);
    float delta = 0;

    // slope represented by b angle (in radian)
    float slope = 0;
    const float MAX_SLOPE_IN_RADIAN = 50.0f / 180.0f * M_PI_F;  // 50(degree) max seem best value for walkable slope

    delta = fabs(x - i_x);  // check x-axis movement
    if (delta > 0.0f)       // check to avoid divide by 0
    {
        // compute slope
        float slope = atan(ac / delta);
        if (slope < MAX_SLOPE_IN_RADIAN)
        {
            x = i_x;
            y = i_y;
            z = i_z;
            return true;
        }
    }

    delta = fabs(y - i_y);  // check y-axis movement
    if (delta > 0.0f)       // check to avoid divide by 0
    {
        // compute slope
        slope = atan(ac / delta);
        if (slope < MAX_SLOPE_IN_RADIAN)
        {
            x = i_x;
            y = i_y;
            z = i_z;
            return true;
        }
    }

    return false;
}

// Get random point by handling different situation depending of if the unit is flying/swimming/walking
bool Map::GetReachableRandomPosition(Unit* unit, float& x, float& y, float& z, float radius)
{
    float i_x = x;
    float i_y = y;
    float i_z = z;

    bool isFlying;
    bool isSwimming = true;
    switch (unit->GetTypeId())
    {
        case TYPEID_PLAYER:
            isFlying = static_cast<Player*>(unit)->IsFlying();
            break;
        case TYPEID_UNIT:
            isFlying = static_cast<Creature*>(unit)->IsFlying();
            isSwimming = static_cast<Creature*>(unit)->IsSwimming();
            break;
        default:
            sLog.outError("Map::GetReachableRandomPosition> Unsupported unit (%s) is passed!", unit->GetGuidStr().c_str());
            return false;
    }

    if (radius < 0.1f)
    {
        sLog.outError("Map::GetReachableRandomPosition> Invalid radius (%f) for %s", radius, unit->GetGuidStr().c_str());
        return false;
    }

    bool newDestAssigned;
    if (isFlying)
    {
        newDestAssigned = GetRandomPointInTheAir(i_x, i_y, i_z, radius);
    }
    else
    {
        GridMapLiquidData liquid_status;
        GridMapLiquidStatus res = m_TerrainData->getLiquidStatus(i_x, i_y, i_z, MAP_ALL_LIQUIDS, &liquid_status);
        if (isSwimming && (res & (LIQUID_MAP_UNDER_WATER | LIQUID_MAP_IN_WATER)))
        {
            newDestAssigned = GetRandomPointUnderWater(i_x, i_y, i_z, radius, liquid_status);
        }
        else
        {
            newDestAssigned = GetReachableRandomPointOnGround(i_x, i_y, i_z, radius);
        }
    }

    if (newDestAssigned)
    {
        x = i_x;
        y = i_y;
        z = i_z;
        return true;
    }

    return false;
}

#ifdef ENABLE_ELUNA

/**
 * @brief Returns the Eluna engine associated with this map.
 *
 * @return Eluna* The active Eluna instance.
 */
Eluna* Map::GetEluna() const
{
    if (sElunaConfig->IsElunaCompatibilityMode())
    {
        return sWorld.GetEluna();
    }

    return eluna;
}
#endif /* ENABLE_ELUNA */
