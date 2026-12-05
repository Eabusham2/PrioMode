/* bridge.h - the C interface between the GameMode window (C, src/gamemode/gui.c)
 * and the C++ parts of PrioMode: the game priority monitor (MaxPrioGames),
 * saved priority rules (Task Priority Memory) and their tab pages. */
#ifndef PRIOMODE_BRIDGE_H
#define PRIOMODE_BRIDGE_H

#include <windows.h>

#ifdef __cplusplus
extern "C" {
#endif

#define PM_APP_NAME        "PrioMode"
#define PM_APP_VERSION     "1.0.0"

/* Posted to the host window when the priority monitor's view changed. */
#define WM_APP_PRIO        (WM_APP + 10)

/* Load games settings and saved rules, then start the priority monitor.
 * font/bold are the host's fonts; pages use them so all tabs match. */
int  pm_init(HWND host, HINSTANCE instance, HFONT font, HFONT bold);
/* Stop the monitor. Restores game priorities as MaxPrioGames did on quit. */
void pm_shutdown(void);

/* Tab pages: child windows sized to the given rectangle of the host. */
HWND pm_create_games_page(HWND parent, int x, int y, int width, int height);
HWND pm_create_rules_page(HWND parent, int x, int y, int width, int height);
/* The host shows a page; refresh it from the latest monitor state. */
void pm_page_shown(HWND page);

/* WM_APP_PRIO handler: refresh visible pages. */
void pm_on_monitor_changed(void);
/* Processes currently held at Realtime by PrioMode (MaxPrioGames' counter). */
int  pm_realtime_count(void);
/* Saved rules applied to at least one running process right now. */
int  pm_active_rule_count(void);

/* GameMode engine protector (see engine.h). Thread-safe. */
int  pm_protect(unsigned long pid, const char *lpath, const char *lname);

/* A PrioMode dialog (picker / rule editor) is open; the host defers to it. */
HWND pm_modal_window(void);

/* Open the rule editor for a program from GameMode's Processes tab. */
void pm_edit_rule_for(HWND owner, const char *exe_name);

/* Start with Windows via a Task Scheduler logon task (MaxPrioGames). */
int  pm_startup_enabled(void);
/* Returns 1 on success; on failure writes a message into error. */
int  pm_set_startup(int enable, char *error, int error_size);

/* Tray: add "Add an open window to Games" items to menu with ids
 * base..base+max-1. pm_tray_window_chosen(id - base) adds that program. */
int  pm_tray_fill_windows(HMENU menu, UINT base, int max);
void pm_tray_window_chosen(int index);

/* --smoke-test: exercise the window, every tab and the data paths. */
int  pm_smoke_test(HWND host, HWND tab, const wchar_t *report_path);
/* --benchmark: measure idle CPU/memory of the running app. */
void pm_benchmark_begin(void);
int  pm_benchmark_report(const wchar_t *report_path, unsigned seconds);

#ifdef __cplusplus
}
#endif

#endif /* PRIOMODE_BRIDGE_H */
