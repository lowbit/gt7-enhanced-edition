/* SPDX-License-Identifier: GPL-3.0-only */
/* Host stand-in for the SDK's header, see tests/fake_sdk.c. */
#pragma once
#include <stddef.h>
#include <stdint.h>
#include <sys/types.h>
#define KERNEL_OFFSET_PROC_P_VMSPACE 0x200
uint32_t kernel_get_fw_version(void);
int32_t kernel_copyin(const void *from, intptr_t to, size_t size);
int32_t kernel_copyout(intptr_t from, void *to, size_t size);
uint64_t kernel_getlong(intptr_t address);
intptr_t kernel_get_proc(pid_t pid);
int kernel_get_vmem_protection(pid_t pid, intptr_t address, size_t size);
int kernel_mprotect(pid_t pid, intptr_t address, size_t size, int protection);
intptr_t kernel_dynlib_dlsym(pid_t pid, uint32_t library, const char *name);
uint64_t kernel_get_ucred_authid(pid_t pid);
int32_t kernel_set_ucred_authid(pid_t pid, uint64_t authid);
int32_t kernel_get_ucred_caps(pid_t pid, uint8_t caps[16]);
int32_t kernel_set_ucred_caps(pid_t pid, const uint8_t caps[16]);
