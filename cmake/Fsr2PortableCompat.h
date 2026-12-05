#pragma once

#include <cstdlib>
#include <cwchar>
#include <iterator>
#include <locale>

template <size_t Size>
inline void wcscpy_s(wchar_t (&dest)[Size], const wchar_t* source)
{
    std::wcsncpy(dest, source, Size - 1);
    dest[Size - 1] = L'\0';
}

#ifndef _countof
#define _countof(array) std::size(array)
#endif
