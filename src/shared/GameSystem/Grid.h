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

#ifndef MANGOS_GRID_H
#define MANGOS_GRID_H

#include <unordered_set>
#include "Platform/Define.h"
#include "TypeContainer.h"
#include "TypeContainerVisitor.h"

/**
 * @brief Grid is a logical segment of the game world represented inside MaNGOS.
 *
 * Grid is bind at compile time to a particular type of object which
 * we call it the object of interest.  There are many types of loader,
 * specially, dynamic loader, static loader, or on-demand loader.  There's
 * a subtle difference between dynamic loader and on-demand loader but
 * this is implementation specific to the loader class.  From the
 * Grid's perspective, the loader meets its API requirement is suffice.
 */

template <typename ACTIVE_OBJECT, typename WORLD_CONTAINER, typename GRID_CONTAINER>
class Grid
{
    public:

        template<class SPECIFIC_OBJECT>
        /**
         * @brief an object of interested enters the grid
         *
         * @param obj
         * @return bool
         */
        bool AddWorldObject(SPECIFIC_OBJECT* obj)
        {
            return i_worldContainer.template insert<SPECIFIC_OBJECT>(obj);
        }

        template<class SPECIFIC_OBJECT>
        /**
         * @brief an object of interested exits the grid
         *
         * @param obj
         * @return bool
         */
        bool RemoveWorldObject(SPECIFIC_OBJECT* obj)
        {
            return i_worldContainer.template remove<SPECIFIC_OBJECT>(obj);
        }

        template<class SPECIFIC_OBJECT>
        /**
         * @brief Inserts a container type object into the grid.
         *
         * @param obj
         * @return bool
         */
        bool AddGridObject(SPECIFIC_OBJECT* obj)
        {
            if (obj->IsActiveObject())
            {
                m_activeGridObjects.insert(obj);
            }

            return i_gridContainer.template insert<SPECIFIC_OBJECT>(obj);
        }

        template<class SPECIFIC_OBJECT>
        /**
         * @brief Removes a container type object from the grid
         *
         * @param obj
         * @return bool
         */
        bool RemoveGridObject(SPECIFIC_OBJECT* obj)
        {
            if (obj->IsActiveObject())
            {
                m_activeGridObjects.erase(obj);
            }

            return i_gridContainer.template remove<SPECIFIC_OBJECT>(obj);
        }

        /**
         * @brief Stops counting an object that stays in the grid as active.
         *
         * @param obj
         */
        void RemoveActiveObject(const void* obj)
        {
            m_activeGridObjects.erase(obj);
        }

        template<class T>
        void Visit(TypeContainerVisitor<T, GRID_CONTAINER>& visitor)
        {
            visitor.Visit(i_gridContainer);
        }

        template<class T>
        void Visit(TypeContainerVisitor<T, WORLD_CONTAINER>& visitor)
        {
            visitor.Visit(i_worldContainer);
        }

        size_t ActiveObjectsInGrid() const
        {
            return m_activeGridObjects.size() + i_worldContainer.template count<ACTIVE_OBJECT>(nullptr);
        }

    private:
        GRID_CONTAINER  i_gridContainer;
        WORLD_CONTAINER i_worldContainer;
        std::unordered_set<const void*> m_activeGridObjects;
};

#endif
