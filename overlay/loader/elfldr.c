/* Copyright (C) 2024 John Törnblom

This program is free software; you can redistribute it and/or modify it
under the terms of the GNU General Public License as published by the
Free Software Foundation; either version 3, or (at your option) any
later version.

This program is distributed in the hope that it will be useful,
but WITHOUT ANY WARRANTY; without even the implied warranty of
MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
GNU General Public License for more details.

You should have received a copy of the GNU General Public License
along with this program; see the file COPYING. If not, see
<http://www.gnu.org/licenses/>.  */

#include <elf.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <sys/mman.h>
#include <sys/ptrace.h>
#include <sys/socket.h>
#include <sys/syscall.h>
#include <sys/sysctl.h>

#include <sys/event.h>
#include <sys/un.h>
#include <sys/user.h>
#include <sys/wait.h>

#include <ps5/kernel.h>

#include "elfldr.h"
#include "elfldr_log.h"
#include "pt.h"
#include "nid.h"

#ifndef IPV6_2292PKTOPTIONS
#define IPV6_2292PKTOPTIONS 25
#endif

/**
 * Convenient macros.
 **/
#define ROUND_PG(x) (((x) + (PAGE_SIZE - 1)) & ~(PAGE_SIZE - 1))
#define TRUNC_PG(x) ((x) & ~(PAGE_SIZE - 1))
#define PFLAGS(x)   ((((x) & PF_R) ? PROT_READ  : 0) | \
		     (((x) & PF_W) ? PROT_WRITE : 0) | \
		     (((x) & PF_X) ? PROT_EXEC  : 0))

/**
 * Context structure for the ELF loader.
 **/
typedef struct elfldr_ctx {
  uint8_t* elf;
  pid_t    pid;

  intptr_t base_addr;
  size_t   base_size;
  void*    base_mirror;
} elfldr_ctx_t;

/**
* Parse a R_X86_64_RELATIVE relocatable.
**/
static int
r_relative(elfldr_ctx_t *ctx, Elf64_Rela* rela) {
  intptr_t* loc = ctx->base_mirror + rela->r_offset;
  intptr_t val = ctx->base_addr + rela->r_addend;

  *loc = val;

  return 0;
}

/**
 * Resolve a symbol in target process using its encoded NID.
 **/
static intptr_t
elfldr_resolve_sym(pid_t pid, const char* name) {
  char nid[12];
  nid_encode(name, nid);
  return pt_resolve(pid, nid);
}

/**
 * Parse R_X86_64_GLOB_DAT and R_X86_64_JUMP_SLOT relocatables.
 **/
static int
r_glob_dat(elfldr_ctx_t *ctx, Elf64_Rela* rela, Elf64_Sym* symtab, const char* strtab, uint32_t r_sym) {
  intptr_t* loc = (intptr_t*)(ctx->base_mirror + rela->r_offset);
  Elf64_Sym* sym = &symtab[r_sym];
  const char* name = strtab + sym->st_name;
  intptr_t val = 0;

  if(sym->st_shndx != SHN_UNDEF) {
    val = ctx->base_addr + sym->st_value;
  } else {
    val = elfldr_resolve_sym(ctx->pid, name);
    if(!val) {
      if(ELF64_ST_BIND(sym->st_info) == STB_WEAK) {
        val = 0;
      } else {
        LOG_PRINTF("elfldr: unable to resolve symbol '%s'\n", name);
        return -1;
      }
    }
  }

  *loc = val;
  return 0;
}

/**
 * Parse R_X86_64_64 relocatables.
 **/
static int
r_direct_64(elfldr_ctx_t *ctx, Elf64_Rela* rela, Elf64_Sym* symtab, const char* strtab, uint32_t r_sym) {
  intptr_t* loc = (intptr_t*)(ctx->base_mirror + rela->r_offset);
  Elf64_Sym* sym = &symtab[r_sym];
  const char* name = strtab + sym->st_name;
  intptr_t val = 0;

  if(sym->st_shndx != SHN_UNDEF) {
    val = ctx->base_addr + sym->st_value;
  } else {
    val = elfldr_resolve_sym(ctx->pid, name);
    if(!val) {
      if(ELF64_ST_BIND(sym->st_info) == STB_WEAK) {
        val = 0;
      } else {
        LOG_PRINTF("elfldr: unable to resolve symbol '%s'\n", name);
        return -1;
      }
    }
  }

  *loc = val + rela->r_addend;
  return 0;
}

/**
 * Parse a PT_LOAD program header.
 **/
static int
data_load(elfldr_ctx_t *ctx, Elf64_Phdr *phdr) {
  void* data = ctx->base_mirror + phdr->p_vaddr;

  if(!phdr->p_memsz) {
    return 0;
  }

  if(!phdr->p_filesz) {
    return 0;
  }

  memcpy(data, ctx->elf+phdr->p_offset, phdr->p_filesz);

  return 0;
}

/**
 * Load an ELF into the address space of a process with the given pid.
 **/
intptr_t
elfldr_load(pid_t pid, uint8_t *elf) {
  Elf64_Ehdr *ehdr = (Elf64_Ehdr*)elf;
  Elf64_Phdr *phdr = (Elf64_Phdr*)(elf + ehdr->e_phoff);
  Elf64_Shdr *shdr = (Elf64_Shdr*)(elf + ehdr->e_shoff);

  elfldr_ctx_t ctx = {.elf = elf, .pid=pid};

  size_t min_vaddr = -1;
  size_t max_vaddr = 0;

  int error = 0;

  // Compute size of virtual memory region (PT_LOAD only).
  for(int i=0; i<ehdr->e_phnum; i++) {
    if(phdr[i].p_type != PT_LOAD) {
      continue;
    }
    if(phdr[i].p_vaddr < min_vaddr) {
      min_vaddr = phdr[i].p_vaddr;
    }

    if(max_vaddr < phdr[i].p_vaddr + phdr[i].p_memsz) {
      max_vaddr = phdr[i].p_vaddr + phdr[i].p_memsz;
    }
  }

  min_vaddr = TRUNC_PG(min_vaddr);
  max_vaddr = ROUND_PG(max_vaddr);
  ctx.base_size = max_vaddr - min_vaddr;

  int flags = MAP_PRIVATE | MAP_ANONYMOUS;
  int prot = PROT_READ | PROT_WRITE;
  if(ehdr->e_type == ET_DYN) {
    ctx.base_addr = 0;
  } else if(ehdr->e_type == ET_EXEC) {
    ctx.base_addr = min_vaddr;
    flags |= MAP_FIXED;
  } else {
    LOG_PUTS("elfldr_load: ELF type not supported");
    return 0;
  }

  if(!(ctx.base_mirror=calloc(1, ctx.base_size))) {
    LOG_PERROR("calloc");
    return 0;
  }

  // Reserve an address space of sufficient size.
  if((ctx.base_addr=pt_mmap(pid, ctx.base_addr, ctx.base_size, prot,
			    flags, -1, 0)) == -1) {
    LOG_PT_PERROR(pid, "pt_mmap");
    free(ctx.base_mirror);
    return 0;
  }

  LOG_PRINTF("elfldr_load: allocated remote base_addr=0x%lx (size=0x%lx)\n",
             (unsigned long)ctx.base_addr, (unsigned long)ctx.base_size);

  // Parse program headers.
  for(int i=0; i<ehdr->e_phnum && !error; i++) {
    switch(phdr[i].p_type) {
    case PT_LOAD:
      error = data_load(&ctx, &phdr[i]);
      break;
    }
  }

  // Apply relocations.
  for(int i=0; i<ehdr->e_shnum && !error; i++) {
    if(shdr[i].sh_type != SHT_RELA) {
      continue;
    }

    Elf64_Shdr* symtab_shdr = &shdr[shdr[i].sh_link];
    Elf64_Sym* symtab = (Elf64_Sym*)(elf + symtab_shdr->sh_offset);
    Elf64_Shdr* strtab_shdr = &shdr[symtab_shdr->sh_link];
    const char* strtab = (const char*)(elf + strtab_shdr->sh_offset);

    Elf64_Rela* rela = (Elf64_Rela*)(elf + shdr[i].sh_offset);
    for(int j=0; j<shdr[i].sh_size/sizeof(Elf64_Rela) && !error; j++) {
      uint32_t r_type = (uint32_t)(rela[j].r_info & 0xffffffffl);
      uint32_t r_sym  = (uint32_t)(rela[j].r_info >> 32);

      switch(r_type) {
      case R_X86_64_RELATIVE:
	error = r_relative(&ctx, &rela[j]);
	break;

      case R_X86_64_GLOB_DAT:
      case R_X86_64_JMP_SLOT:
	error = r_glob_dat(&ctx, &rela[j], symtab, strtab, r_sym);
	break;

      case R_X86_64_64:
	error = r_direct_64(&ctx, &rela[j], symtab, strtab, r_sym);
	break;

      default:
	LOG_PRINTF("elfldr: unsupported relocation type 0x%x\n", r_type);
	break;
      }
    }
  }

  if(pt_copyin(ctx.pid, ctx.base_mirror, ctx.base_addr, ctx.base_size)) {
    LOG_PERROR("pt_copyin");
    error = 1;
  }

  // Set protection bits on mapped segments.
  for(int i=0; i<ehdr->e_phnum && !error; i++) {
    if(phdr[i].p_type != PT_LOAD || phdr[i].p_memsz == 0) {
      continue;
    }

    if(phdr[i].p_flags & PF_X) {
      if(kernel_mprotect(pid, ctx.base_addr + phdr[i].p_vaddr,
                         ROUND_PG(phdr[i].p_memsz),
                         PFLAGS(phdr[i].p_flags))) {
	LOG_PERROR("kernel_mprotect");
	error = 1;
      }
    } else {
      if(pt_mprotect(pid, ctx.base_addr + phdr[i].p_vaddr,
		     ROUND_PG(phdr[i].p_memsz),
		     PFLAGS(phdr[i].p_flags))) {
	LOG_PT_PERROR(pid, "pt_mprotect");
	error = 1;
      }
    }
  }

  if(pt_msync(pid, ctx.base_addr, ctx.base_size, MS_SYNC)) {
    LOG_PT_PERROR(pid, "pt_msync");
    error = 1;
  }

  free(ctx.base_mirror);

  if(error) {
    LOG_PRINTF("elfldr_load: failed with error\n");
    pt_munmap(pid, ctx.base_addr, ctx.base_size);
    return 0;
  }

  LOG_PRINTF("elfldr_load: successfully loaded, entry=0x%lx\n",
             (unsigned long)(ctx.base_addr + ehdr->e_entry));
  return ctx.base_addr + ehdr->e_entry;
}

