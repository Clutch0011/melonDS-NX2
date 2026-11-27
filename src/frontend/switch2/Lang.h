/*
    Copyright 2016-2026 melonDS team

    This file is part of melonDS.

    melonDS is free software: you can redistribute it and/or modify it under
    the terms of the GNU General Public License as published by the Free
    Software Foundation, either version 3 of the License, or (at your option)
    any later version.

    melonDS is distributed in the hope that it will be useful, but WITHOUT ANY
    WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS
    FOR A PARTICULAR PURPOSE. See the GNU General Public License for more details.

    You should have received a copy of the GNU General Public License along
    with melonDS. If not, see http://www.gnu.org/licenses/.
*/

#ifndef SWITCH2_LANG_H
#define SWITCH2_LANG_H

#include <string>
#include <vector>

namespace Switch2
{

// The interface's languages. The English text is the key of each
// translation (LangKorean.inc); text without one is shown in English.
enum class Language { English, Korean, Count };

Language UiLanguage();
void SetUiLanguage(Language language);

// The console's language (System Settings), as one of ours: English for
// those we do not have.
Language SystemLanguage();

// The text in the interface's language.
const char* T(const char* english);

// printf with the format in the interface's language. A translation keeps
// the conversions of the English format, in the same order.
std::string TF(const char* englishFormat, ...) __attribute__((format(printf, 1, 2)));

// The English texts T was asked for that have no translation in the
// current language, each once (for the log and the tests).
std::vector<std::string> TakeMissingTranslations();

}

#endif
