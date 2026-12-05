/* GameMode engine + PrioMode protector, on a real process.
 *
 * Starts a disposable helper outside %WinDir% and asks the GameMode engine
 * (the helper is started through a short-lived cmd.exe so it is not this
 * process's descendant, which GameMode always protects as "itself")
 * (Nuclear mode, list only - nothing is closed) what it would do with it:
 *   no protector          -> would close it (Nuclear closes unknown programs)
 *   protector says HARD   -> kept, even when blacklisted (a recognized game)
 *   protector says KEEP   -> kept, unless blacklisted (a saved priority rule) */
#include "engine.h"
#include "config.h"
#include "known_lists.h"
#include <tlhelp32.h>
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

/* PID of a running process with this exe name whose parent is parent_pid. */
static DWORD find_child(const char *exe_name, DWORD parent_pid)
{
    DWORD found = 0;
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    PROCESSENTRY32 pe;
    if (snap == INVALID_HANDLE_VALUE) return 0;
    pe.dwSize = sizeof(pe);
    if (Process32First(snap, &pe)) {
        do {
            if (pe.th32ParentProcessID == parent_pid && lstrcmpiA(pe.szExeFile, exe_name) == 0) found = pe.th32ProcessID;
        } while (!found && Process32Next(snap, &pe));
    }
    CloseHandle(snap);
    return found;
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
    char temp[MAX_PATH], dir[MAX_PATH], exe[MAX_PATH], cmd[MAX_PATH * 3], event_name[128], shell[MAX_PATH];
    STARTUPINFOA si;
    PROCESS_INFORMATION pi, launcher;
    HANDLE stop = NULL, helper = NULL;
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
    GetSystemDirectoryA(shell, sizeof(shell));
    lstrcatA(shell, "\\cmd.exe");
    wsprintfA(cmd, "\"%s\" /d /c start \"\" /b \"%s\" \"%s\"", shell, exe, event_name);
    ZeroMemory(&si, sizeof(si)); si.cb = sizeof(si);
    ZeroMemory(&launcher, sizeof(launcher));
    if (!CreateProcessA(shell, cmd, NULL, NULL, FALSE, CREATE_NO_WINDOW, NULL, NULL, &si, &launcher)) {
        fprintf(stderr, "FAIL: start launcher\n");
        return 1;
    }
    {
        int tries;
        for (tries = 0; tries < 100 && !g_helper_pid; ++tries) {
            g_helper_pid = find_child("PrioProtectHelper.exe", launcher.dwProcessId);
            if (!g_helper_pid) Sleep(50);
        }
    }
    WaitForSingleObject(launcher.hProcess, 10000);   /* the parent is gone: not our descendant */
    CloseHandle(launcher.hThread);
    CloseHandle(launcher.hProcess);
    if (!g_helper_pid || !(helper = OpenProcess(SYNCHRONIZE | PROCESS_TERMINATE, FALSE, g_helper_pid))) {
        fprintf(stderr, "FAIL: find helper\n");
        return 1;
    }
    pi.hProcess = helper;
    Sleep(200);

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
    }
    DeleteFileA(exe);
    RemoveDirectoryA(dir);
    return failed;
}
