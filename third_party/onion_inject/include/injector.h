/* Based on OnionHEN libNineS/include/injector.h (GPL-3.0-or-later). */
#pragma once

#include <stdbool.h>
#include <stdint.h>
#include <pthread.h>
#include <sys/mman.h>
#include <sys/ptrace.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <ps5/nid.h>
#include <onion/pt.h>
#include <onion/ucred.h>

typedef struct __scefunctions {
  int (*sceKernelDebugOutText)(int channel, const char* msg);
  int (*elf_main)(void* payload_args);
  void* payload_args;
  int (*pthread_create_ptr)(pthread_t*, const pthread_addr_t*,
                            void* (*)(void*), void*);
} SCEFunctions;

#ifdef __cplusplus
extern "C" {
#endif

extern int attached;
extern SCEFunctions sce_functions;

int stager(SCEFunctions* functions);
uint32_t get_shellcode_size();
int inject_elf(pid_t pid, void* elf);
void init_remote_function_pointers(pid_t pid);

intptr_t elfldr_load(pid_t pid, uint8_t* elf);
intptr_t elfldr_payload_args(pid_t pid);

#ifdef __cplusplus
}
#endif
