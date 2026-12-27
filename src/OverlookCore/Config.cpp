#include "Overlook.h"
#include "Common.h"

// Config ini DEFINITIONS (declarations live in Common.h's namespace Config).
// Moved here from the GUI pkg's main.cpp together with the data path so BOTH
// binaries -- OverlookApp (GUI) and OverlookCli (console) -- link exactly one
// definition per variable regardless of which package set they pull in.

namespace Config {
INI_BOOL(import_data, false, "Import historical data from CSV");
INI_BOOL(use_internet_m1_data, false, "Download M1 data from Internet");
INI_BOOL(wait_mt4, false, "Wait for MT4 to respond");
INI_BOOL(have_sys_signal, false, "Use system signal money management");
INI_BOOL(fixed_tplimit, false, "Use fixed take-profit level");
INI_STRING(arg_addr, "127.0.0.1", "Host address");
INI_INT(arg_port, 42000, "Host port");
INI_INT(start_time, 0, "Starting time");
INI_INT(server_port, 17001, "Server listening port");
INI_INT(server_max_sessions, 100, "Server max simultaneous client sessions");
INI_STRING(server_title, "Unnamed server", "Server title");
INI_INT(mem_budget_mb, 1024, "Hard cap (MB) on resident runtime cache memory in interactive sessions; 0 or less = unlimited");
INI_BOOL(compress_v2, true, "Storage-v2 P3: write compressed value columns on -import (flipped ON by Seppo 2026-12-23 after the purge-rebuild verified; reader-side support landed with tasks 22/24)");
INI_INT(l1_cache_mb, 256, "Storage-v2 P4: budget cap (MB) on the L1 converted-window cache; 0 or less = no L1 enforcement");
INI_INT(scratch_mb, 512, "Storage-v2 P6 #31: byte cap (MB) on disk-backed f64 scratch under tmp\\scratch; LRU-swept, never permanent residence; 0 or less disables sweeping");
INI_INT(indcache_mb, 64, "Storage-v2 P7 #32: byte cap (MB) on the indicator-validity manifest tree under tmp\\indcache; class-dominant LRU sweep (automated yields to human); 0 or less disables sweeping");
INI_STRING(metaeditor_path, "", "G6 handoff seam (task 042): explicit full path to MetaEditor executable; empty = auto-locate via terminal folders then PATH; set-but-missing refuses with a named reason");

INI_BOOL(email_enable, false, "Enable email autochartist events");
INI_STRING(email_user, "", "Email username");
INI_STRING(email_pass, "", "Email password");
INI_STRING(email_server, "", "Email server");
INI_INT(email_port, 0, "Email port");
};