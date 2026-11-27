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

// Images built into the program. The logo is melonDS's melon
// (res/melon384.png), made into 96x96 RGBA by tools/switch2-logo.py.

const unsigned char kLogoRGBA[] = {
#embed "../../../res/switch2/logo96.rgba"
};
const unsigned long kLogoRGBASize = sizeof(kLogoRGBA);
