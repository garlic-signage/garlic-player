/*
 garlic-player: SMIL Player for Digital Signage
 Copyright (C) 2026 Nikolaos Sagiadinos <garlic@saghiadinos.de>
 This file is part of the GarlicSignage source code

 This program is free software: you can redistribute it and/or modify
 it under the terms of the GNU Affero General Public License, version 3,
 as published by the Free Software Foundation.

 This program is distributed in the hope that it will be useful,
 but WITHOUT ANY WARRANTY; without even the implied warranty of
 MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 GNU Affero General Public License for more details.

 You should have received a copy of the GNU Affero General Public License
 along with this program.  If not, see <http://www.gnu.org/licenses/>.
*/
#include "common/text.hpp"

#if !(defined(__cpp_lib_to_chars) && __cpp_lib_to_chars >= 201611L)
#include <locale>
#include <sstream>
#include <system_error>
#endif

namespace garlic::core::common
{
    std::string toLower(std::string_view text)
    {
        std::string result(text);
        for (char &c : result)
        {
            if (c >= 'A' && c <= 'Z')
                c = static_cast<char>(c - 'A' + 'a');
        }
        return result;
    }

    std::string toHex(std::span<const std::uint8_t> bytes)
    {
        constexpr std::string_view digits = "0123456789abcdef";

        std::string result;
        result.reserve(bytes.size() * 2);
        for (std::uint8_t byte : bytes)
        {
            result.push_back(digits[byte >> 4]);
            result.push_back(digits[byte & 0x0f]);
        }
        return result;
    }

    std::from_chars_result fromChars(const char *first, const char *last, double &value)
    {
#if defined(__cpp_lib_to_chars) && __cpp_lib_to_chars >= 201611L
        return std::from_chars(first, last, value);
#else
        // Only the number goes into the stream: libc++ also collects letters of hex numbers, so "960px" would fail at
        // the "p". Like from_chars no leading white space and no '+'.
        const char *end    = first;
        auto        digits = [&end, last]
        {
            const char *begin = end;
            while (end != last && *end >= '0' && *end <= '9')
                ++end;
            return end != begin;
        };
        if (end != last && *end == '-')
            ++end;
        bool number = digits();
        if (end != last && *end == '.')
        {
            ++end;
            number = digits() || number;
        }
        if (!number)
            return {first, std::errc::invalid_argument};
        if (end != last && (*end == 'e' || *end == 'E'))
        {
            const char *mantissa_end = end++;
            if (end != last && (*end == '-' || *end == '+'))
                ++end;
            if (!digits())
                end = mantissa_end; // "2em": the e belongs to the unit
        }

        std::istringstream in(std::string(first, end));
        in.imbue(std::locale::classic());
        double read = 0;
        in >> read;
        if (in.fail())
            return {first, std::errc::invalid_argument};
        value = read;
        return {end, std::errc()};
#endif
    }
}
