/* Copyright 2027(Tomoya Bansho@tomoya-kwansei) */
/* A program that pretends to be Z3, for tests/z3_process_test.sh. DOROTHY_FAKE_Z3 says how it
   behaves, and DOROTHY_FAKE_VERSION which version it has. */
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#include <windows.h>
#else
#include <unistd.h>
#endif

/* Adds to a file as long as it runs, so that the test sees whether it was stopped. */
static void wait_forever(void) {
    for (;;) {
        FILE *file = fopen(getenv("DOROTHY_FAKE_ALIVE"), "a");
        if (file) {
            fputc('.', file);
            fclose(file);
        }
#ifdef _WIN32
        Sleep(50);
#else
        usleep(50000);
#endif
    }
}

static void crash(void) {
    fflush(stdout);
#ifdef _WIN32
    TerminateProcess(GetCurrentProcess(), 0xC0000005);
#else
    raise(SIGKILL);
#endif
}

/* Writes more than a pipe holds. */
static void write_errors(void) {
    for (int i = 0; i < 100000; ++i) puts("(error \"line 1 column 1: no\")");
}

int main(int argc, char **argv) {
    const char *mode = getenv("DOROTHY_FAKE_Z3"), *version = getenv("DOROTHY_FAKE_VERSION");
    const char *rest = "(:reason-unknown \"\")\n";
    unsigned long long hash = 14695981039346656037ull;
    static char names[1000]; /* as in "(get-value (a0 a1 ))" */
    const char *start = "(get-value (", *matched = start;
    int byte, has_names = 0, is_done = 0;
    if (!mode) mode = "";
    if (argc == 2 && !strcmp(argv[1], "--version")) {
        printf("%s\n", version ? version : "Z3 version 4.16.0 - 64 bit");
        return !strcmp(mode, "version fails");
    }
    if (!strcmp(mode, "nothing")) return 0;
    if (!strcmp(mode, "no input")) { puts("unsat"); return 0; }
    if (!strcmp(mode, "endless")) for (;;) puts("unsat");
    if (!strcmp(mode, "errors first")) write_errors();
    if (!strcmp(mode, "closed input")) fclose(stdin);
#ifdef _WIN32
    _setmode(0, _O_BINARY);
#endif
    for (int i = 1; i < argc; ++i) for (char *c = argv[i]; *c; ++c) hash = (hash ^ (unsigned char)*c) * 1099511628211ull;
    while (strcmp(mode, "closed input") && (byte = getchar()) != EOF) {
        hash = (hash ^ byte) * 1099511628211ull;
        if (is_done) continue;
        if (!*matched && byte != ')' && has_names < 999) names[has_names++] = byte;
        else if (!*matched) is_done = 1;
        else matched = byte == *matched ? matched + 1 : start;
    }
    if (!strcmp(mode, "hang")) wait_forever();
    if (!strcmp(mode, "crash")) { printf("unsat\n%sdorothy-end\n", rest); crash(); }
    if (!strcmp(mode, "cut off")) { puts("unsat"); return 0; }
    if (!strcmp(mode, "deep")) { for (int i = 0; i < 30000; ++i) putchar('('); return 0; }
    const char *value = !strcmp(mode, "large value") ? "9223372036854775808" : !strcmp(mode, "negative") ? "(-\n   7)" : NULL;
    char number[30];
    if (!strcmp(mode, "echo") || !strcmp(mode, "wrong name")) { /* what it got */
        snprintf(number, sizeof(number), "%llu", hash / 2);
        value = number;
    }
    if (value) {
        printf("sat\r\n%s", rest);
        if (has_names) putchar('(');
        for (char *name = strtok(names, " "); name; name = strtok(NULL, " "))
            printf("(%s%s %s)\n", name, !strcmp(mode, "wrong name") ? "b" : "", value);
        puts(has_names ? ")\ndorothy-end" : "dorothy-end");
        return 0;
    }
    if (!strcmp(mode, "unknown")) puts("unknown\n(:reason-unknown \"canceled\")");
    else printf("unsat\n%s", rest);
    if (has_names) puts("(error \"model is not available\")");
    puts("dorothy-end");
    fflush(stdout);
    if (!strcmp(mode, "answer and hang")) wait_forever();
    return !strcmp(mode, "status") ? 3 : has_names > 0;
}
