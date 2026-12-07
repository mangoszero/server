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

#ifndef MANGOS_CELLIMPL_H
#define MANGOS_CELLIMPL_H

#include "Platform/Define.h"
#include "Cell.h"
#include "Map.h"
#include <algorithm>
#include <cmath>

inline Cell::Cell(CellPair const& p)
{
    data.Part.grid_x = p.x_coord / MAX_NUMBER_OF_CELLS;
    data.Part.grid_y = p.y_coord / MAX_NUMBER_OF_CELLS;
    data.Part.cell_x = p.x_coord % MAX_NUMBER_OF_CELLS;
    data.Part.cell_y = p.y_coord % MAX_NUMBER_OF_CELLS;
    data.Part.nocreate = 0;
    data.Part.reserved = 0;
}

inline CellArea Cell::CalculateCellArea(float x, float y, float radius)
{
    if (radius <= 0.0f)
    {
        CellPair center = MaNGOS::ComputeCellPair(x, y).normalize();
        return CellArea(center, center);
    }

    return CellArea
    (
        MaNGOS::ComputeCellPair(x - radius, y - radius).normalize(),
            MaNGOS::ComputeCellPair(x + radius, y + radius).normalize());
}

template<class T, class CONTAINER>
    inline void Cell::Visit(const CellPair& standing_cell, TypeContainerVisitor<T, CONTAINER> &visitor, Map& m, const WorldObject& obj, float radius) const
{
    Cell::Visit(standing_cell, visitor, m, obj.Where().X(), obj.Where().Y(), radius + obj.Where().Extent());
}

template<class T, class CONTAINER>
    inline void Cell::Visit(const CellPair& standing_cell, TypeContainerVisitor<T, CONTAINER> &visitor, Map& m, float x, float y, float radius) const
{
    if (standing_cell.x_coord >= TOTAL_NUMBER_OF_CELLS_PER_MAP || standing_cell.y_coord >= TOTAL_NUMBER_OF_CELLS_PER_MAP)
    {
        return;
    }

    // no jokes here... Actually placing ASSERT() here was good idea, but
    // we had some problems with DynamicObjects, which pass radius = 0.0f (DB issue?)
    // maybe it is better to just return when radius <= 0.0f?
    if (radius <= 0.0f)
    {
        m.Visit(*this, visitor);
        return;
    }
    // lets limit the upper value for search radius
    if (radius > 333.0f)
    {
        radius = 333.0f;
    }

    // lets calculate object coord offsets from cell borders.
    CellArea area = Cell::CalculateCellArea(x, y, radius);
    // if radius fits inside standing cell
    if (!area)
    {
        m.Visit(*this, visitor);
        return;
    }

    CellPair& begin_cell = area.low_bound;
    CellPair& end_cell = area.high_bound;
    // visit all cells, found in CalculateCellArea()
    // if the area is more than 5 cells wide both ways, the corners of the
    // square are mostly outside the circle: VisitCircle visits only the cells
    // the circle reaches
    if (((end_cell.x_coord - begin_cell.x_coord) > 4) && ((end_cell.y_coord - begin_cell.y_coord) > 4))
    {
        VisitCircle(visitor, m, begin_cell, end_cell, x, y, radius);
        return;
    }

    // ALWAYS visit standing cell first!!! Since we deal with small radiuses
    // it is very essential to call visitor for standing cell firstly...
    m.Visit(*this, visitor);

    // loop the cell range
    for (uint32 loopX = begin_cell.x_coord; loopX <= end_cell.x_coord; ++loopX)
    {
        for (uint32 loopY = begin_cell.y_coord; loopY <= end_cell.y_coord; ++loopY)
        {
            CellPair cell_pair(loopX, loopY);
            // lets skip standing cell since we already visited it
            if (cell_pair != standing_cell)
            {
                Cell r_zone(cell_pair);
                r_zone.data.Part.nocreate = data.Part.nocreate;
                m.Visit(r_zone, visitor);
            }
        }
    }
}

template<class T, class CONTAINER>
    inline void Cell::VisitCircle(TypeContainerVisitor<T, CONTAINER> &visitor, Map& m, const CellPair& begin_cell, const CellPair& end_cell, float x, float y, float radius) const
{
    // Visit the cells column by column. Within a column the circle is
    // tallest at the column edge nearest to its centre, or across its centre
    // in the centre's own column: visit the rows it covers there. Cell column
    // cell_x covers world x from (cell_x - CENTER_GRID_CELL_ID) *
    // SIZE_OF_GRID_CELL up to the next column, as MaNGOS::ComputeCellPair()
    // assigns cells.
    for (uint32 cell_x = begin_cell.x_coord; cell_x <= end_cell.x_coord; ++cell_x)
    {
        const double column_low = (double(cell_x) - CENTER_GRID_CELL_ID) * SIZE_OF_GRID_CELL;
        const double column_high = column_low + SIZE_OF_GRID_CELL;

        double dx = 0.0;
        if (x < column_low)
        {
            dx = column_low - x;
        }
        else if (x > column_high)
        {
            dx = x - column_high;
        }

        if (dx > radius)
        {
            continue;
        }

        const float half_height = float(std::sqrt(double(radius) * radius - dx * dx));
        const CellPair low = MaNGOS::ComputeCellPair(x, y - half_height).normalize();
        const CellPair high = MaNGOS::ComputeCellPair(x, y + half_height).normalize();
        const uint32 y_start = std::max(low.y_coord, begin_cell.y_coord);
        const uint32 y_end = std::min(high.y_coord, end_cell.y_coord);

        for (uint32 cell_y = y_start; cell_y <= y_end; ++cell_y)
        {
            CellPair cell_pair(cell_x, cell_y);
            Cell r_zone(cell_pair);
            r_zone.data.Part.nocreate = data.Part.nocreate;
            m.Visit(r_zone, visitor);
        }
    }
}

template<class T>
    inline void Cell::VisitGridObjects(const WorldObject* center_obj, T& visitor, float radius, bool dont_load)
{
    CellPair p(MaNGOS::ComputeCellPair(center_obj->Where().X(), center_obj->Where().Y()));
    Cell cell(p);
    if (dont_load)
    {
        cell.SetNoCreate();
    }
    TypeContainerVisitor<T, GridTypeMapContainer > gnotifier(visitor);
    cell.Visit(p, gnotifier, *center_obj->GetMap(), *center_obj, radius);
}

template<class T>
    inline void Cell::VisitWorldObjects(const WorldObject* center_obj, T& visitor, float radius, bool dont_load)
{
    CellPair p(MaNGOS::ComputeCellPair(center_obj->Where().X(), center_obj->Where().Y()));
    Cell cell(p);
    if (dont_load)
    {
        cell.SetNoCreate();
    }
    TypeContainerVisitor<T, WorldTypeMapContainer > gnotifier(visitor);
    cell.Visit(p, gnotifier, *center_obj->GetMap(), *center_obj, radius);
}

template<class T>
    inline void Cell::VisitAllObjects(const WorldObject* center_obj, T& visitor, float radius, bool dont_load)
{
    CellPair p(MaNGOS::ComputeCellPair(center_obj->Where().X(), center_obj->Where().Y()));
    Cell cell(p);
    if (dont_load)
    {
        cell.SetNoCreate();
    }
    TypeContainerVisitor<T, GridTypeMapContainer > gnotifier(visitor);
    TypeContainerVisitor<T, WorldTypeMapContainer > wnotifier(visitor);
    cell.Visit(p, gnotifier, *center_obj->GetMap(), *center_obj, radius);
    cell.Visit(p, wnotifier, *center_obj->GetMap(), *center_obj, radius);
}

template<class T>
    inline void Cell::VisitGridObjects(float x, float y, Map* map, T& visitor, float radius, bool dont_load)
{
    CellPair p(MaNGOS::ComputeCellPair(x, y));
    Cell cell(p);
    if (dont_load)
    {
        cell.SetNoCreate();
    }
    TypeContainerVisitor<T, GridTypeMapContainer > gnotifier(visitor);
    cell.Visit(p, gnotifier, *map, x, y, radius);
}

template<class T>
    inline void Cell::VisitWorldObjects(float x, float y, Map* map, T& visitor, float radius, bool dont_load)
{
    CellPair p(MaNGOS::ComputeCellPair(x, y));
    Cell cell(p);
    if (dont_load)
    {
        cell.SetNoCreate();
    }
    TypeContainerVisitor<T, WorldTypeMapContainer > gnotifier(visitor);
    cell.Visit(p , gnotifier, *map, x, y, radius);
}

template<class T>
    inline void Cell::VisitAllObjects(float x, float y, Map* map, T& visitor, float radius, bool dont_load)
{
    CellPair p(MaNGOS::ComputeCellPair(x, y));
    Cell cell(p);
    if (dont_load)
    {
        cell.SetNoCreate();
    }
    TypeContainerVisitor<T, GridTypeMapContainer > gnotifier(visitor);
    TypeContainerVisitor<T, WorldTypeMapContainer > wnotifier(visitor);
    cell.Visit(p, gnotifier, *map, x, y, radius);
    cell.Visit(p, wnotifier, *map, x, y, radius);
}

#endif
