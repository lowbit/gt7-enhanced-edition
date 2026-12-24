/* SPDX-License-Identifier: GPL-3.0-only */
/* GT7 01.710.000 RVAs; the first group is Offline Mode's own code. */
offline_load = 0x008367f0;
offline_save = 0x034003cd;
offline_write = 0x034003f0;
offline_filter = 0x03402222;
online_object = 0x0245e27b;
file_open = 0x03449920;
game_record = 0x0088b710;
online_read = 0x00888530;
online_apply = 0x00889ec0;
online_forget = 0x0082f6b0;
online_manager = 0x067c1390;
own_files = 0x067c13b0;
game_wait = 0x008304a0;
/* Import stubs. */
mutex_lock = 0x03f0a460;
mutex_unlock = 0x03f0a470;
game_new = 0x03f0a300;
game_delete = 0x03f0ce30;
file_read = 0x03f0d530;
file_close = 0x03f0d540;
process_time = 0x03f0d6c0;
initial_user = 0x03f0c410;
hide_splash = 0x03f0c370;
dialog_used = 0x03f0b1a0;
dialog_init = 0x03f0b7d0;
dialog_open = 0x03f0b7e0;
dialog_update = 0x03f0b800;
dialog_result = 0x03f0b7b0;
dialog_end = 0x03f0b7f0;
state = 0x07156ec8;
SECTIONS {
 . = 0x009f9aa0;
 .code : { *(.text*) }
 . = 0x055e7d48;
 .career_data : { *(.career_choices) *(.career_data) }
 /DISCARD/ : { *(.eh_frame*) *(.comment*) *(.note*) }
}
ASSERT(SIZEOF(.code) <= 0xc00, "career hook code does not fit")
ASSERT(SIZEOF(.career_data) <= 0x2b8, "career hook texts do not fit")
