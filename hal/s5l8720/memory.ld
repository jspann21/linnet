#include "linnet_target.h"
#include "hal/s5l8720/memory_layout.h"
ENTRY(ln_start)
/* Boot and OS use the common resident window at different lifetimes. The
 * complete next image is staged separately before an SRAM copy replaces it.
 * Native NAND workspaces are outside that resident window, never overlaying
 * OS BSS, stacks, executable staging, recovery or the retained mailbox. */
MEMORY {
#ifdef LINNET_N58_NATIVE_STORAGE_CANDIDATE
 RAM (rwx) : ORIGIN = LINNET_LOAD_ADDRESS, LENGTH = LINNET_GAME_SLOT_OFFSET
 DISKGROUP (rw) : ORIGIN = LN_N58_DISK_GROUP_START, LENGTH = LN_N58_DISK_GROUP_BYTES
 GAME (rwx) : ORIGIN = LINNET_LOAD_ADDRESS + LINNET_GAME_SLOT_OFFSET, LENGTH = LINNET_GAME_SLOT_BYTES
 PLAYER (rw) : ORIGIN = LN_N58_PLAYER_START, LENGTH = LN_N58_PLAYER_BYTES
#else
 RAM (rwx) : ORIGIN = LINNET_LOAD_ADDRESS, LENGTH = LINNET_OS_CAPACITY
#endif
 ECC (rw) : ORIGIN = LN_N58_ECC_START, LENGTH = LN_N58_ECC_BYTES
 VOLUME (rw) : ORIGIN = LN_N58_VOLUME_START, LENGTH = LN_N58_VOLUME_BYTES
 FILESYSTEM (rw) : ORIGIN = LN_N58_FILESYSTEM_START, LENGTH = LN_N58_FILESYSTEM_BYTES
 USB (rw) : ORIGIN = LN_N58_USB_START, LENGTH = LN_N58_USB_BYTES
 AUDIO (rw) : ORIGIN = LN_N58_AUDIO_START, LENGTH = LN_N58_AUDIO_BYTES
 MMU (rw) : ORIGIN = LN_N58_MMU_START, LENGTH = LN_N58_MMU_BYTES
 DISPLAY (rw) : ORIGIN = LN_N58_DISPLAY_START, LENGTH = LN_N58_DISPLAY_BYTES
 RECOVERY (rw) : ORIGIN = LINNET_LOADER_SNAPSHOT, LENGTH = LINNET_LOADER_CAPACITY
 TITLES (rw) : ORIGIN = LINNET_MUSIC_TITLES_ADDRESS, LENGTH = LINNET_MUSIC_TITLES_BYTES
 CAPTURE (rw) : ORIGIN = LINNET_LOADER_SNAPSHOT + LINNET_LOADER_CAPACITY, LENGTH = LINNET_LCD_WIDTH_ASM * LINNET_LCD_HEIGHT_ASM * 2
 MAILBOX (rw) : ORIGIN = LINNET_MAILBOX_ADDRESS, LENGTH = LINNET_MAILBOX_BYTES
 CODEC (rw) : ORIGIN = LN_N58_CODEC_START, LENGTH = LN_N58_CODEC_BYTES
 RIMAGE (rw) : ORIGIN = LN_N58_RECOVERY_IMAGE_START, LENGTH = LN_N58_RECOVERY_IMAGE_BYTES
 GCPREFIX (rw) : ORIGIN = LN_N58_ROOT_GC_PREFIX_START, LENGTH = LN_N58_ROOT_GC_PREFIX_BYTES
}
SECTIONS {
 .vectors : { KEEP(*(.vectors)) } > RAM
 .text : { *(.text.startup) KEEP(*(.native_boot_abi)) KEEP(*(.native_recovery_update)) *(.text*) *(.rodata*) } > RAM
 __code_end = .;
 .data : {
#ifdef LINNET_N58_NATIVE_STORAGE_CANDIDATE
   . = ALIGN(32); __player_data = .;
   *services_music_*(.data*)
   *services_files_*(.data*)
   *services_notes_*(.data*)
   *services_photos_*(.data*)
   *services_video_*(.data*)
   *services_games_*(.data*)
   *services_audio_*(.data*)
   *services_display_*(.data*)
   *generated_linnet_ui.c.o(.data*)
   . = ALIGN(32); __player_data_end = .;
#endif
   *(.data*) . = ALIGN(32);
 } > RAM
 __image_end = .;
#ifdef LINNET_N58_NATIVE_STORAGE_CANDIDATE
 .player_bss (NOLOAD) : ALIGN(32) {
   __player_bss = .;
   *services_music_*(.bss*)
   *services_files_*(.bss*)
   *services_notes_*(.bss*)
   *services_photos_*(.bss*)
   *services_video_*(.bss*)
   *services_games_*(.bss*)
   *services_audio_*(.bss*)
   *services_display_*(.bss*)
   *generated_linnet_ui.c.o(.bss*)
   . = ALIGN(32); __player_bss_end = .;
 } > PLAYER
 .player_media (NOLOAD) : ALIGN(32) {
   *(.player_canvas)
   *(.player_video)
   *(.player_framebuffer)
   *(.video_overlay)
   *generated_linnet_ui.c.o(.media_workspace)
   *services_photos_*(.media_workspace)
   *services_video_*(.media_workspace)
   *services_music_coverflow*(.media_workspace)
   *services_games_*(.media_workspace)
 } > PLAYER
 .cover_low (NOLOAD) : ALIGN(32) { *(.cover_low) } > PLAYER
 .cover_high (NOLOAD) : ALIGN(32) { *(.cover_high) } > PLAYER
 .native_owner (NOLOAD) : ALIGN(32) {
   __native_owner_start = .; *(.native_owner)
   . = ALIGN(32); __native_owner_end = .;
 } > PLAYER
 .disk_group (NOLOAD) : { *(.disk_group) } > DISKGROUP
 .game_slot (NOLOAD) : { __game_slot = .; . += LENGTH(GAME); __game_slot_end = .; } > GAME
#endif
 .bss (NOLOAD) : { . = ALIGN(32); __bss_start = .;
#ifdef LINNET_N58_NATIVE_STORAGE_CANDIDATE
   __player_defaults = .; . += __player_data_end - __player_data;
#endif
   *(.bss*) *(COMMON) . = ALIGN(32); __bss_end = .; } > RAM
 .music_metadata (NOLOAD) : { *(.music_metadata) } > RAM
 .media_workspace (NOLOAD) : { *(.media_workspace) *(.media_workspace.snapshot) *(.media_workspace.mount) } > CODEC
 .stacks (NOLOAD) : {
  . = ALIGN(8); . += 1024; __abort_stack = .;
  . += 1024; __undef_stack = .; . += 2048; __irq_stack = .;
  . += 1024; __fiq_stack = .; . += 32768; __stack_top = .;
 } > RAM
 .dram.ecc (NOLOAD) : { *(.dram.ecc) } > ECC
 .dram.volume (NOLOAD) : { *(.dram.volume) } > VOLUME
 .dram.filesystem (NOLOAD) : { *(.dram.filesystem) } > FILESYSTEM
 .dram.usb (NOLOAD) : { *(.dram.usb) } > USB
 .dram.audio (NOLOAD) : { *(.dram.audio) } > AUDIO
 .dram.mmu (NOLOAD) : { *(.dram.mmu) } > MMU
 .dram.display (NOLOAD) : { *(.dram.display) } > DISPLAY
 .recovery_native (NOLOAD) : { *(.recovery_native) } > RECOVERY
 .root_gc_prefix (NOLOAD) : { *(.root_gc_prefix) } > GCPREFIX
 .music_titles (NOLOAD) : { *(.music_titles) } > TITLES
 .dev_capture (NOLOAD) : { *(.dev_capture) } > CAPTURE
 .noinit (NOLOAD) : { KEEP(*(.noinit*)) } > MAILBOX
 .persistent_handoff (LINNET_MAILBOX_ADDRESS + 0x100) (NOLOAD) : { . += 0x80; } > MAILBOX
 .memory_policy_handoff (LINNET_MAILBOX_ADDRESS + 0x180) (NOLOAD) : { . += 0x40; } > MAILBOX
 .display_failure_handoff (LINNET_MAILBOX_ADDRESS + 0x200) (NOLOAD) : { . += 0x80; } > MAILBOX
 .storage_progress_handoff (LINNET_MAILBOX_ADDRESS + 0x280) (NOLOAD) : { . += 0x80; } > MAILBOX
 .link_handoff (LINNET_MAILBOX_ADDRESS + 0x300) (NOLOAD) : { . += 0x80; } > MAILBOX
 .native_boot_handoff (LINNET_MAILBOX_ADDRESS + 0x380) (NOLOAD) : { . += 0x200; } > MAILBOX
 .native_boot_receipt (LINNET_MAILBOX_ADDRESS + 0x580) (NOLOAD) : { . += 0x40; } > MAILBOX
 .native_recovery_image (NOLOAD) : { . += LENGTH(RIMAGE); } > RIMAGE
 /DISCARD/ : { *(.comment) *(.ARM.exidx*) *(.ARM.extab*) *(.note*) }
 ASSERT(SIZEOF(.vectors)==64,"ARM1176 native vectors require 64 bytes")
 ASSERT((ADDR(.vectors)&31)==0,"ARM1176 VBAR must be 32-byte aligned")
 ASSERT(SIZEOF(.noinit)<=0x100,"Crash record overlaps persistent handoff")
 ASSERT(__stack_top<=ORIGIN(RAM)+LENGTH(RAM),"Native resident RAM overflow")
#ifdef LINNET_N58_NATIVE_STORAGE_CANDIDATE
 ASSERT(LINNET_STAGE_ADDRESS+LINNET_STAGE_CAPACITY<=ORIGIN(DISKGROUP),"Firmware staging overlaps disk group")
 ASSERT(ORIGIN(DISKGROUP)+LENGTH(DISKGROUP)<=ORIGIN(RECOVERY),"Disk group overlaps recovery")
 ASSERT(ORIGIN(GAME)+LENGTH(GAME)<=ORIGIN(ECC),"Game slot overlaps NAND workspace")
 ASSERT(ORIGIN(CODEC)+LENGTH(CODEC)<=ORIGIN(PLAYER),"Codec overlaps player services")
 ASSERT(ORIGIN(PLAYER)+LENGTH(PLAYER)<=ORIGIN(MAILBOX),"Player services overlap retained memory")
#endif
 ASSERT(ORIGIN(RAM)+LENGTH(RAM)<=ORIGIN(ECC),"Native image overlaps NAND workspaces")
 ASSERT(ORIGIN(FILESYSTEM)+LENGTH(FILESYSTEM)<=ORIGIN(USB),"NAND workspaces overlap USB")
 ASSERT(ORIGIN(FILESYSTEM)+LENGTH(FILESYSTEM)<=ORIGIN(AUDIO),"Filesystem overlaps audio")
 ASSERT(ORIGIN(AUDIO)+LENGTH(AUDIO)<=ORIGIN(USB),"Audio overlaps USB")
 ASSERT(ORIGIN(USB)+LENGTH(USB)<=ORIGIN(DISPLAY),"USB overlaps display")
 ASSERT((ORIGIN(MMU)&0x3fff)==0,"ARM1176 first-level table must be 16K aligned")
 ASSERT(ORIGIN(DISPLAY)+LENGTH(DISPLAY)<=ORIGIN(MMU),"Display overlaps page tables")
 ASSERT(ORIGIN(MMU)+LENGTH(MMU)<=LINNET_STAGE_ADDRESS,"Page tables overlap staging")
 ASSERT(ORIGIN(DISPLAY)+LENGTH(DISPLAY)<=LINNET_STAGE_ADDRESS,"Display overlaps image staging")
 ASSERT(ORIGIN(TITLES)+LENGTH(TITLES)<=ORIGIN(CODEC),"Codec overlaps music titles")
 ASSERT(ORIGIN(CAPTURE)+LENGTH(CAPTURE)<=ORIGIN(CODEC),"Codec overlaps screenshot capture")
 ASSERT(ORIGIN(RECOVERY)+LENGTH(RECOVERY)<=ORIGIN(CODEC),"Codec overlaps recovery")
 ASSERT(LINNET_STAGE_ADDRESS+LINNET_STAGE_CAPACITY<=ORIGIN(CODEC),"Codec overlaps Link staging")
 ASSERT(ORIGIN(CODEC)+LENGTH(CODEC)<=ORIGIN(MAILBOX),"Codec overlaps retained state")
 ASSERT(LINNET_STAGE_ADDRESS+LINNET_STAGE_CAPACITY<=LINNET_LOADER_SNAPSHOT,"Image staging overlaps recovery")
 ASSERT(SIZEOF(.recovery_native)<=LINNET_LOADER_CAPACITY,"Native recovery workspace overflow")
 ASSERT(SIZEOF(.media_workspace)<=LENGTH(CODEC),"CPU media workspace overflow")
 ASSERT(ORIGIN(CAPTURE)+LENGTH(CAPTURE)<=ORIGIN(TITLES),"Capture overlaps title cache")
 ASSERT(ORIGIN(CAPTURE)+LENGTH(CAPTURE)<=ORIGIN(RIMAGE),"Capture overlaps immutable recovery readback")
 ASSERT(ORIGIN(RECOVERY)+LENGTH(RECOVERY)<=ORIGIN(RIMAGE),"Recovery workspace overlaps immutable image")
 ASSERT(ORIGIN(RIMAGE)+LENGTH(RIMAGE)<=ORIGIN(TITLES),"Immutable recovery image overlaps music titles")
 ASSERT(ORIGIN(RIMAGE)+LENGTH(RIMAGE)<=ORIGIN(GCPREFIX),"Recovery image overlaps GC prefix cache")
 ASSERT(ORIGIN(GCPREFIX)+LENGTH(GCPREFIX)<=ORIGIN(TITLES),"GC prefix cache overlaps music titles")
 ASSERT(SIZEOF(.root_gc_prefix)<=LENGTH(GCPREFIX),"GC prefix cache overflow")
 ASSERT(LINNET_STAGE_ADDRESS+LINNET_STAGE_CAPACITY<=ORIGIN(RIMAGE),"Link staging overlaps immutable recovery image")
 ASSERT(ORIGIN(TITLES)+LENGTH(TITLES)<=ORIGIN(MAILBOX)-8192,"Resources overlap retained state")
 ASSERT(ORIGIN(MAILBOX)+LENGTH(MAILBOX)<=LN_N58_RAM_END,"Native memory exceeds N58 SDRAM")
}
