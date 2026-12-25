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
 * @file Chat.cpp
 * @brief Chat system implementation
 *
 * This file implements the chat system including:
 * - Message formatting and color codes
 * - Shift-link parsing (item, spell, quest links)
 * - Channel message routing
 * - Whisper, say, yell, emote handling
 * - GM command parsing and execution
 * - Language filtering
 *
 * The chat system supports various message types with different
 * visibility ranges and formatting requirements.
 *
 * @see ChatHandler for command handling
 * @see Channel for channel chat
 */



#include <algorithm>
#include <cstring>
#include <string>
#include <vector>
#include "Chat.h"
#include "Language.h"
#include "WorldSession.h"
#include "CommandMgr.h"
#include "Util.h"
#include "Database/DatabaseEnv.h"
#include "WorldPacket.h"
#include "Opcodes.h"
#include "Log.h"
#include "World.h"
#include "ObjectMgr.h"
#include "ObjectGuid.h"
#include "Player.h"
#include "GridNotifiersImpl.h"
#include "CellImpl.h"
#include "AccountMgr.h"
#include "SpellMgr.h"
#include "PoolManager.h"
#include "GameEventMgr.h"
#include "AuctionHouseBot/AuctionHouseBot.h"
#ifdef ENABLE_ELUNA
#include "LuaEngine.h"
#endif /* ENABLE_ELUNA */

namespace
{
    // longer descriptions are cut, so that every command stays on one or two lines of the chat window
    std::string::size_type const MAX_SHORT_HELP = 100;
    // number of sub-command names shown behind a command group
    size_t const MAX_GROUP_NAMES = 6;
    // the client keeps about this many chat lines
    size_t const MAX_SEARCH_RESULTS = 100;

    std::string Trim(std::string const& str)
    {
        static char const blanks[] = " \t\r\n";
        std::string::size_type const first = str.find_first_not_of(blanks);
        return first == std::string::npos ? std::string() : str.substr(first, str.find_last_not_of(blanks) - first + 1);
    }

    /**
     * @brief Reduces a help text to a one-line description.
     *
     * Help texts start with "Syntax: .command <arguments>", followed by the description. A few
     * have the description behind " - " on the first line, or have no syntax line at all.
     */
    std::string GetShortHelp(std::string const& help)
    {
        std::string text;
        std::string::size_type pos = 0;
        while (pos < help.size() && text.empty())
        {
            std::string::size_type end = help.find('\n', pos);
            if (end == std::string::npos)
            {
                end = help.size();
            }

            std::string const line = Trim(help.substr(pos, end - pos));
            pos = end + 1;

            // "Syntax: .command", also in translated texts, or a further line ".command"
            std::string::size_type const colon = line.find(": .");
            if (line.compare(0, 7, "Syntax:") == 0 || (colon != std::string::npos && colon < 24) || line.compare(0, 1, ".") == 0)
            {
                std::string::size_type const dash = line.find(" - ");
                if (dash != std::string::npos)
                {
                    text = Trim(line.substr(dash + 3));
                }
            }
            else
            {
                text = line;
            }
        }

        // the first sentence is enough; a very short one is usually an abbreviation
        for (std::string::size_type dot = text.find(". "); dot != std::string::npos; dot = text.find(". ", dot + 1))
        {
            if (dot >= 12)
            {
                text.erase(dot);
                break;
            }
        }

        if (text.size() > MAX_SHORT_HELP)
        {
            std::string::size_type cut = text.rfind(' ', MAX_SHORT_HELP);
            if (cut == std::string::npos || cut == 0)
            {
                // do not cut a UTF-8 character in two
                for (cut = MAX_SHORT_HELP; cut > 0 && (text[cut] & 0xC0) == 0x80; --cut) {}
            }

            text = text.substr(0, cut) + "...";
        }
        else if (!text.empty() && text[text.size() - 1] == '.')
        {
            text.erase(text.size() - 1);
        }

        return text;
    }

    /// Help texts use "|" for "or", but in the chat window it starts a colour or link code and has to be doubled
    std::string EscapeForChat(std::string text)
    {
        for (std::string::size_type pos = text.find('|'); pos != std::string::npos; pos = text.find('|', pos + 2))
        {
            text.insert(pos, 1, '|');
        }

        return text;
    }

    bool CompareCommandNames(ChatCommand const* a, ChatCommand const* b)
    {
        return strcmp(a->Name, b->Name) < 0;
    }

    /// The command search stops at the first command group with a matching name, so a later entry with the same name can not be used
    bool IsHiddenByGroup(ChatCommand const* table, uint32 index)
    {
        for (uint32 i = 0; i < index; ++i)
        {
            if (table[i].ChildCommands && strcmp(table[i].Name, table[index].Name) == 0)
            {
                return true;
            }
        }

        return false;
    }
}

/**
 * @brief Returns the help text of a command in the language of the session.
 */
std::string ChatHandler::GetCommandHelp(ChatCommand const& command)
{
    std::string helpText = command.Help;

    // the console always uses the default text
    if (m_session && !helpText.empty())
    {
        sCommandMgr.GetCommandHelpLocaleString(command.Id, m_session->GetSessionDbLocaleIndex(), &helpText);
    }

    return helpText;
}

/**
 * @brief Collects the commands of a table that may be used here, sorted by name.
 *
 * Only for display: the order of the table itself decides which command an abbreviation means.
 */
std::vector<ChatCommand*> ChatHandler::GetSortedCommands(ChatCommand* table)
{
    std::vector<ChatCommand*> commands;
    for (uint32 i = 0; table[i].Name != NULL; ++i)
    {
        // a sub-command without a name is the parent command itself
        if (table[i].Name[0] && isAvailable(table[i]) && !IsHiddenByGroup(table, i))
        {
            commands.push_back(&table[i]);
        }
    }

    std::stable_sort(commands.begin(), commands.end(), CompareCommandNames);
    return commands;
}

/**
 * @brief Prints one line of a command list: the name and a short description.
 *
 * @param path The name to show, with the parent commands if needed.
 * @param command The command.
 */
void ChatHandler::ShowCommandLine(std::string const& path, ChatCommand& command)
{
    std::string info;
    if (command.ChildCommands)
    {
        // a command group has no help text of its own, unless it can be used without a sub-command
        for (uint32 i = 0; command.ChildCommands[i].Name != NULL && info.empty(); ++i)
        {
            if (!command.ChildCommands[i].Name[0] && isAvailable(command.ChildCommands[i]))
            {
                info = GetShortHelp(GetCommandHelp(command.ChildCommands[i]));
            }
        }

        std::vector<ChatCommand*> const childs = GetSortedCommands(command.ChildCommands);
        std::string names;
        for (size_t i = 0; i < childs.size() && i < MAX_GROUP_NAMES; ++i)
        {
            names += (i ? ", " : "") + std::string(childs[i]->Name);
        }

        if (childs.size() > MAX_GROUP_NAMES)
        {
            names += ", ...";
        }

        if (!names.empty())
        {
            info += (info.empty() ? "[" : " [") + names + "]";
        }
    }
    else
    {
        info = GetShortHelp(GetCommandHelp(command));
    }

    // colours are for the chat window only
    std::string line = m_session ? "    |cffffd100" + path + "|r" : "    " + path;
    if (!info.empty())
    {
        line += " - " + (m_session ? EscapeForChat(info) : info);
    }

    SendSysMessage(line.c_str());
}

/**
 * @brief Displays the available subcommands for a command table.
 *
 * @param table The subcommand table to display.
 * @param cmd The parent command name.
 * @return true if any subcommands were shown; otherwise false.
 */
bool ChatHandler::ShowHelpForSubCommands(ChatCommand* table, char const* cmd)
{
    std::vector<ChatCommand*> const commands = GetSortedCommands(table);
    if (commands.empty())
    {
        return false;
    }

    if (table == getCommandTable())
    {
        SendSysMessage(LANG_AVIABLE_CMD);
    }
    else
    {
        PSendSysMessage(LANG_SUBCMDS_LIST, cmd);
    }

    for (std::vector<ChatCommand*>::const_iterator itr = commands.begin(); itr != commands.end(); ++itr)
    {
        ShowCommandLine((*itr)->Name, **itr);
    }

    return true;
}

/**
 * @brief Collects the commands whose name or help text contains a word.
 *
 * @param table The command table to search, with all sub-commands.
 * @param parent The name of the parent command with a trailing space, or an empty string.
 * @param word The word to find, in lower case.
 * @param byName Output: commands with the word in the name.
 * @param byText Output: commands with the word in the help text only.
 */
void ChatHandler::SearchCommands(ChatCommand* table, std::string const& parent, std::wstring const& word, CommandSearchResults& byName, CommandSearchResults& byText)
{
    std::vector<ChatCommand*> const commands = GetSortedCommands(table);
    for (std::vector<ChatCommand*>::const_iterator itr = commands.begin(); itr != commands.end(); ++itr)
    {
        ChatCommand* command = *itr;
        std::string const path = parent + command->Name;

        // the text of a command that also has sub-commands belongs to its nameless sub-command
        std::string help = GetCommandHelp(*command);
        if (command->ChildCommands)
        {
            for (uint32 i = 0; command->ChildCommands[i].Name != NULL; ++i)
            {
                if (!command->ChildCommands[i].Name[0] && isAvailable(command->ChildCommands[i]))
                {
                    help += GetCommandHelp(command->ChildCommands[i]);
                }
            }
        }

        if (Utf8FitTo(path, word))
        {
            byName.push_back(CommandSearchResults::value_type(path, command));
        }
        else if (Utf8FitTo(help, word))
        {
            byText.push_back(CommandSearchResults::value_type(path, command));
        }

        if (command->ChildCommands)
        {
            SearchCommands(command->ChildCommands, path + " ", word, byName, byText);
        }
    }
}

/**
 * @brief Displays all commands whose name or help text contains a word.
 *
 * @param word The word to find.
 * @return true if the word could be searched for; false if it is empty or no valid text.
 */
bool ChatHandler::ShowHelpForSearch(std::string const& word)
{
    std::string const search = Trim(word);
    std::wstring wsearch;
    if (search.empty() || !Utf8toWStr(search, wsearch))
    {
        return false;
    }

    wstrToLower(wsearch);

    CommandSearchResults results;
    CommandSearchResults byText;
    SearchCommands(getCommandTable(), "", wsearch, results, byText);
    results.insert(results.end(), byText.begin(), byText.end());

    if (results.empty())
    {
        PSendSysMessage("No command found for '%s'.", search.c_str());
        return true;
    }

    PSendSysMessage("Commands found for '%s': %u", search.c_str(), uint32(results.size()));
    for (size_t i = 0; i < results.size(); ++i)
    {
        if (i == MAX_SEARCH_RESULTS)
        {
            PSendSysMessage("    ... and %u more. Try a longer word.", uint32(results.size() - i));
            break;
        }

        ShowCommandLine(results[i].first, *results[i].second);
    }

    return true;
}

/**
 * @brief Displays help text and subcommands for a command path.
 *
 * @param table The command table to search.
 * @param cmd The command path to resolve.
 * @param parentName The command the table belongs to, if it is not the main table.
 * @return true if help content was shown; otherwise false.
 */
bool ChatHandler::ShowHelpForCommand(ChatCommand* table, const char* cmd, char const* parentName /*= ""*/)
{
    char const* oldCmd = cmd;
    ChatCommand* command = NULL;
    ChatCommand* parentCommand = NULL;

    ChatCommand* showCommand = NULL;
    ChatCommand* childCommands = NULL;

    ChatCommandSearchResult res = FindCommand(table, cmd, command, &parentCommand);

    switch (res)
    {
        case CHAT_COMMAND_OK:
        {
            // for "" subcommand use parent command if any for subcommands list output
            if (strlen(command->Name) == 0 && parentCommand)
            {
                showCommand = parentCommand;
            }
            else
            {
                showCommand = command;
            }

            childCommands = showCommand->ChildCommands;
            break;
        }
        case CHAT_COMMAND_UNKNOWN_SUBCOMMAND:
            showCommand = command;
            childCommands = showCommand->ChildCommands;
            break;
        case CHAT_COMMAND_UNKNOWN:
            // not show command list at error in first level command find fail
            childCommands = table != getCommandTable() || strlen(oldCmd) == 0 ? table : NULL;
            command = NULL;
            break;
    }

    if (command && !command->Help.empty())
    {
        std::string const helpText = GetCommandHelp(*command);
        SendSysMessage((m_session ? EscapeForChat(helpText) : helpText).c_str());
    }

    if (childCommands)
    {
        if (ShowHelpForSubCommands(childCommands, showCommand ? showCommand->Name : parentName))
        {
            return true;
        }
    }

    if (command && command->Help.empty())
    {
        SendSysMessage(LANG_NO_HELP_CMD);
    }

    return command || childCommands;
}
