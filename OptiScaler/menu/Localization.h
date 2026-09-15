#pragma once

#include <Config.h>

// Menu strings are kept as UTF-8. The u8 literals used at call sites are passed through the
// MENU_TEXT macro so the source file stays ASCII-only and remains independent of the machine's
// active code page in MSVC.
namespace MenuText
{
inline MenuLanguage activeLanguage = MenuLanguage::English;

inline void SetActiveLanguage(MenuLanguage language) { activeLanguage = language; }

inline bool IsChinese()
{
    return activeLanguage == MenuLanguage::Chinese;
}

inline const char* Get(const char* english, const char* chinese)
{
    return IsChinese() ? chinese : english;
}

inline const char* LanguageName(MenuLanguage language)
{
    return language == MenuLanguage::Chinese ? "\xE4\xB8\xAD\xE6\x96\x87" : "English";
}
} // namespace MenuText

#define MENU_TEXT(english, chinese) ::MenuText::Get((english), reinterpret_cast<const char*>(chinese))
