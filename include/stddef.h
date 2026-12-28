// SPDX-License-Identifier: MIT
#ifndef _EDOS_STDDEF_H
#define _EDOS_STDDEF_H
typedef unsigned long long size_t;
typedef long long ptrdiff_t;
typedef unsigned short wchar_t;
typedef unsigned int wint_t;
#define NULL ((void*)0)
#define offsetof(T, field) ((size_t)&((T *)0)->field)
#endif
