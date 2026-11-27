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

// Horizon has no dynamic loader. glad.c only uses these functions in
// gladLoadGL(), which the Switch 2 frontend never calls: it loads GL with
// gladLoadGLLoader(eglGetProcAddress) instead.

#ifndef MELONDS_SWITCH2_DLFCN_H
#define MELONDS_SWITCH2_DLFCN_H

#define RTLD_NOW    2
#define RTLD_GLOBAL 0x100

static inline void* dlopen(const char* file, int mode) { (void)file; (void)mode; return 0; }
static inline void* dlsym(void* handle, const char* name) { (void)handle; (void)name; return 0; }
static inline int dlclose(void* handle) { (void)handle; return 0; }

#endif
