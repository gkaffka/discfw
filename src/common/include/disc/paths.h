#pragma once
#include <stdbool.h>

const char *disc_run_path(const char *name);
const char *disc_data_path(const char *name);
const char *disc_share_path(const char *name);
const char *disc_libexec_path(const char *name);
const char *disc_music_root(void);
const char *disc_boot_mode(void);
const char *disc_missing(void);
bool disc_has(const char *feature);
