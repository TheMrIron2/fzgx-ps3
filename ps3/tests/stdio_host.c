// See glibc.h.
#include <stdint.h>
#include <stdio.h>

int test_main(int argc, uint32_t* argv);

FILE* test_stdout(void)
{
    return stdout;
}

FILE* test_stderr(void)
{
    return stderr;
}

int main(int argc, char** argv)
{
    static uint32_t args[8];
    int i;

    for (i = 0; i < argc && i < 7; i++) {
        args[i] = (uint32_t) (uintptr_t) argv[i];
    }
    return test_main(argc, args);
}
