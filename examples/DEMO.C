#include <stdio.h>
#ifndef __EFI64DOS__
#error Expected EFI64-DOS
#endif
#if defined(_WIN32) || defined(__linux__)
#error Wrong target
#endif
static const char *message = "Hello from EDOS";
static int counter;
int main(int argc, char **argv)
{
    printf("%s! argc=%d, count=%d, 2+3=%d\n", message, argc, ++counter, 2+3);
    return 0;
}
