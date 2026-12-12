/* Copyright (C) 2024 John Törnblom / OnionHEN
 *
 * Nap ELF vao tien trinh dich (duong tiem payload vao SceShellUI).
 */

#pragma once

#include <stddef.h>
#include <stdint.h>
#include <unistd.h>

#ifdef __cplusplus
extern "C" {
#endif

/** Load ELF image into target process; returns entry VA or 0 on failure. */
intptr_t elfldr_load(pid_t pid, uint8_t *elf);

#ifdef __cplusplus
}
#endif
