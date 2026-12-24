#pragma once
#include <stdbool.h>
#include <stddef.h>
// Whether dir holds this game's whole RomFS: the key files at their exact sizes (which tells the version), the data folder's file count and bytes.
// why: what is wrong, or a line saying it is complete
bool dm_romfs_validate(const char *dir, char *why, size_t why_n);
