#pragma once
#include <stddef.h>

enum evdev_kind { EVDEV_KEYS, EVDEV_TOUCH };

int evdev_find(enum evdev_kind kind, char *path, size_t len);
