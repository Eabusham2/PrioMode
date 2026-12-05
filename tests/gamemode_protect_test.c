/* GameMode engine + PrioMode protector, on a real process.
 *
 * Starts a disposable helper outside %WinDir% and asks the GameMode engine
 * (Nuclear mode, list only - nothing is closed) what it would do with it:
 *   no protector          -> would close it (Nuclear closes unknown programs)
 *   protector says HARD   -> kept, even when blacklisted (a recognized game)
 *   protector says KEEP   -> kept, unless blacklisted (a saved priority rule) */
#include "engine.h"
#include "config.h"
#include "known_lists.h"
#include <stdio.h>
#include <string.h>

static DWORD g_helper_pid;
static int g_verdict;
static int g_seen, g_doomed;

static int protector(unsigned long pid, const char *lpath, const char *lname)
{
    (void)lpath; (void)lname;
    return pid == g_helper_pid ? g_verdict : ENGINE_PROTECT_NONE;
}

static void collect(const char *name, unsigned long pid, unsigned long mem_mb, int doomed, void *user)
{
    (void)name; (void)mem_mb; (void)user;
    if (pid == g_helper_pid) { g_seen = 1; g_doomed = doomed; }
}

static int fate(Engine *e)
{
    g_seen = 0; g_doomed = -1;
    engine_list_running(e, collect, NULL);
    return g_seen ? g_doomed : -1;
}

#define CHECK(cond, msg) do { if (!(cond)) { fprintf(stderr, "FAIL: %s\n", msg); failed = 1; goto done; } } while (0)

int main(int argc, char **argv)
{
    char temp[MAX_PATH], dir[MAX_PATH], exe[MAX_PATH], cmd[MAX_PATH * 2], event_name[128];
    STARTUPINFOA si;
    PROCESS_INFORMATION pi;
    HANDLE stop = NULL;
    Config cfg;
    Engine engine;
    int failed = 0, engine_ready = 0;

    if (argc != 2) return 2;
    ZeroMemory(&pi, sizeof(pi));
    GetTempPathA(sizeof(temp), temp);
    wsprintfA(dir, "%sPrioMode.ProtectTest.%lu", temp, GetCurrentProcessId());
    CreateDirectoryA(dir, NULL);
    wsprintfA(exe, "%s\\PrioProtectHelper.exe", dir);
    if (!CopyFileA(argv[1], exe, FALSE)) { fprintf(stderr, "FAIL: copy helper\n"); return 1; }
    wsprintfA(event_name, "Local\\PrioMode.ProtectTest.%lu", GetCurrentProcessId());
    stop = CreateEventA(NULL, TRUE, FALSE, event_name);
    wsprintfA(cmd, "\"%s\" \"%s\"", exe, event_name);
    ZeroMemory(&si, sizeof(si)); si.cb = sizeof(si);
    if (!CreateProcessA(exe, cmd, NULL, NULL, FALSE, CREATE_NO_WINDOW, NULL, NULL, &si, &pi)) {
        fprintf(stderr, "FAIL: start helper\n");
        return 1;
    }
    g_helper_pid = pi.dwProcessId;
    Sleep(300);

    config_defaults(&cfg);
    cfg.mode = MODE_NUCLEAR;
    engine_init(&engine, &cfg, NULL);
    engine_ready = 1;

    CHECK(fate(&engine) == 1, "Nuclear mode should target an unknown helper");

    engine_set_protector(protector);
    g_verdict = ENGINE_PROTECT_HARD;
    CHECK(fate(&engine) == 0, "a recognized game must be kept");
    g_verdict = ENGINE_PROTECT_KEEP;
    CHECK(fate(&engine) == 0, "a program with a saved priority must be kept");

    strlist_add(&cfg.blacklist, "prioprotecthelper.exe");
    CHECK(fate(&engine) == 1, "the blacklist still closes a program with a saved priority");
    g_verdict = ENGINE_PROTECT_HARD;
    CHECK(fate(&engine) == 0, "the blacklist never closes a recognized game");
    strlist_clear(&cfg.blacklist);

    cfg.mode = MODE_SMART;
    g_verdict = ENGINE_PROTECT_NONE;
    CHECK(fate(&engine) == 0, "Smart mode leaves an unknown, non-junk helper alone");

    engine_set_protector(NULL);
    cfg.mode = MODE_NUCLEAR;
    CHECK(fate(&engine) == 1, "removing the protector restores GameMode behavior");
    CHECK(WaitForSingleObject(pi.hProcess, 0) == WAIT_TIMEOUT, "listing must never close anything");
    printf("GameMode Nuclear verdicts with and without the PrioMode protector passed\n");

done:
    if (engine_ready) engine_destroy(&engine);
    config_free(&cfg);
    if (stop) { SetEvent(stop); CloseHandle(stop); }
    if (pi.hProcess) {
        if (WaitForSingleObject(pi.hProcess, 5000) == WAIT_TIMEOUT) TerminateProcess(pi.hProcess, 9);
        CloseHandle(pi.hProcess);
        CloseHandle(pi.hThread);
    }
    DeleteFileA(exe);
    RemoveDirectoryA(dir);
    return failed;
}
