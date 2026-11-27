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

#ifndef SWITCH2_LOG_H
#define SWITCH2_LOG_H

#include <stdarg.h>

namespace Switch2
{

// The frontend log. A message is only copied to memory; a low-priority
// thread writes the text out a few times a second. Thus logging, even every
// second during a game, does not make the emulation thread wait for the SD
// card, and it does not disturb the timings that it reports.
//
// With toStdout the text goes to stdout (the nxlink host), otherwise to
// melonDS.log in the data directory.
void LogInit(bool toStdout);

// Writes what is left and stops the writer thread.
void LogShutdown();
// While on (from LogInit until the main loop starts), each message is
// written to the file at once, so that a crash during startup leaves the
// log up to it (the writer thread waits up to 250 ms).
void LogSetImmediate(bool on);

// Appends text. Each line starts with the time since startup in seconds.
void LogPrint(const char* fmt, ...) __attribute__((format(printf, 1, 2)));
void LogPrintV(const char* fmt, va_list args);

}

#endif
