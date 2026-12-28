// SPDX-License-Identifier: MIT
#ifndef _EDOS_STDARG_H
#define _EDOS_STDARG_H
typedef char *va_list;
typedef char *__gnuc_va_list;
#define _VA_LIST_DEFINED
#define __GNUC_VA_LIST
#define va_start(ap,last) __builtin_va_start(ap,last)
#define va_copy(dst,src) ((dst)=(src))
#define va_end(ap) ((void)0)
#define va_arg(ap,T) ((sizeof(T)>8 || (sizeof(T)&(sizeof(T)-1))) ? **(T **)(((ap)+=8)-8) : *(T *)(((ap)+=8)-8))
#endif
