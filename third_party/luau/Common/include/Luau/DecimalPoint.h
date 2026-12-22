// CyBryd: the text of numbers, whatever the language of the process. strtod and snprintf use its decimal point, a comma
// for one in two; setlocale changes it at any time, often without the program knowing (graphical libraries do it).
#pragma once

#include <charconv>
#include <stdlib.h>
#include <string.h>
#include <system_error>

namespace Luau
{

/// strtod, but for the decimal point: always '.'.
inline double parseNumber(const char* text, char** end)
{
#if defined(__cpp_lib_to_chars) // else the C library has no languages (Android)
    const char* start = text;
    while (*start == ' ' || (*start >= '\t' && *start <= '\r'))
        start++;

    if (*start == '+' && start[1] != '-')
        start++;

    const char* digits = *start == '-' ? start + 1 : start;
    const bool isHex = digits[0] == '0' && (digits[1] == 'x' || digits[1] == 'X');

    if (((*digits >= '0' && *digits <= '9') || *digits == '.') && !isHex)
    {
        const char* last = digits;
        while ((*last >= '0' && *last <= '9') || *last == '.' || *last == 'e' || *last == 'E' || *last == '+' || *last == '-')
            last++;

        double value = 0;
        const std::from_chars_result result = std::from_chars(start, last, value);
        if (result.ec == std::errc())
        {
            *end = const_cast<char*>(result.ptr);
            return value;
        }
    }
#endif

    return strtod(text, end); // infinities and what is no number
}

/// Puts '.' in the place of the decimal point that snprintf wrote in `text`, a number.
inline void useDecimalPoint(char* text)
{
    const auto isOther = [](char c)
    {
        return c != '\0' && !((c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || strchr("+-. ()#", c));
    };

    while (*text != '\0' && !isOther(*text))
        text++;

    if (*text != '\0')
    {
        const char* rest = text;
        while (isOther(*rest))
            rest++;

        *text = '.';
        memmove(text + 1, rest, strlen(rest) + 1);
    }
}

} // namespace Luau
