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

// The frontend's text faces, built into the program: Noto Sans (SIL Open
// Font License 1.1, res/switch2/fonts/OFL.txt). C23 #embed, which GCC
// supports in C since version 15.

const unsigned char kNotoSansRegular[] = {
#embed "../../../res/switch2/fonts/NotoSans-Regular.ttf"
};
const unsigned long kNotoSansRegularSize = sizeof(kNotoSansRegular);

const unsigned char kNotoSansMedium[] = {
#embed "../../../res/switch2/fonts/NotoSans-Medium.ttf"
};
const unsigned long kNotoSansMediumSize = sizeof(kNotoSansMedium);
