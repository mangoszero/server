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
 * @file IdListTest.cpp
 * @brief Parsing the comma-separated id lists that come out of the config.
 *
 * Map 0 is Eastern Kingdoms, so zero is an id like any other. The parser used to
 * throw it away as "not a number", which made LoadAllGridsOnMaps = "0" do nothing.
 */

#include "TestHarness.h"

#include "Utilities/IdList.h"

#include <vector>

using Ids = std::vector<uint32>;

TEST(IdList_KeepsMapZero)
{
    CHECK((ParseIdList("0") == Ids{ 0 }));
    CHECK((ParseIdList("0,1") == Ids{ 0, 1 }));
    CHECK((ParseIdList(" 1 , \"0\" ") == Ids{ 1, 0 }));
}

TEST(IdList_SkipsWhatIsNotAnId)
{
    CHECK(ParseIdList("").empty());
    CHECK(ParseIdList(" , ,").empty());
    CHECK(ParseIdList("Kalimdor").empty());
    CHECK(ParseIdList("-1").empty());
    CHECK((ParseIdList("1x,530") == Ids{ 530 }));
}
