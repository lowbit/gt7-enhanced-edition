# SPDX-License-Identifier: GPL-3.0-only
PS5_PAYLOAD_SDK ?= /opt/ps5-payload-sdk
include $(PS5_PAYLOAD_SDK)/toolchain/prospero.mk
CFLAGS = -std=c11 -Os -Wall -Wextra -Werror -Ibuild -Ivendor/notify
DEVELOPMENT_CFLAGS = -DGT7_DIAGNOSTICS
PATCH_OBJECTS = build/offline_mode.o build/quick_store_rotation.o \
	build/unlock_power_pack.o build/unlock_vehicle_dlcs.o build/wheel_offset_custom.o \
	build/opening_movie_skip.o build/music_jingle_filter.o \
	build/free_photo_camera.o build/downshift_any_speed.o
# Every rule writes there; a fresh clone does not have it.
$(shell mkdir -p build)
all: build/gt7-ee.elf
build/%.o: patches/%.S
	$(CC) -c -nostdlib $< -o $@
build/assets.h: generate.py data/clean_sites.json data/countries.json patches/manifest.json assets/icon0.png $(PATCH_OBJECTS)
	python3 generate.py
build/race_menu_groups.h: generate.py data/race_menu_groups.json
	python3 generate.py --race-menu
build/page.h: generate.py $(wildcard web/*.html web/*.css web/*.js web/js/*.js web/fonts/*) web/flags.png data/countries.json data/cleaner.json data/clean_blocks.json data/event_names.json data/balance.json data/maps.json
	python3 generate.py --page
build/balance.h: generate.py data/balance.json data/event_names.json
	python3 generate.py --balance
build/clean_program.c: generate.py data/clean_blocks.json
	python3 generate.py --clean-program
build/clean_files.c: generate.py data/cleaner.json src/cleaner.h
	python3 generate.py --clean-files
build/log_lines.h: generate.py src/engine.c src/dealers.c
	python3 generate.py --log-lines
build/hook.o: src/hook.c
	$(CC) -c -Os -fPIC -ffreestanding -fno-builtin -fno-stack-protector -fno-asynchronous-unwind-tables -fvisibility=hidden $< -o $@
build/hook.elf: build/hook.o src/hook.ld
	$(LD) --static -T src/hook.ld build/hook.o -o $@
build/hook.bin: build/hook.elf
	$(OBJCOPY) -O binary --only-section=.blob $< $@
build/hook_blob.h: build/hook.bin build_hook.py
	python3 build_hook.py $(NM)
build/notify.o: vendor/notify/notify.c
	$(CC) -Wall -Werror -O2 -c $< -o $@
# Runs before any library is there (see the file): no calls but those it is handed.
build/start.o: src/start.c
	$(CC) -c -Os -std=c11 -Wall -Wextra -Werror -fPIC -ffreestanding -fno-builtin -fno-stack-protector -fno-asynchronous-unwind-tables -fvisibility=hidden $< -o $@
build/live_boot.o: src/live_boot.S src/live_bridge.h
	$(CC) -c $< -o $@
build/live_bridge.o: src/live_bridge.c src/live_bridge.h src/hud_tree.h src/menu_runtime.h
	$(CC) -c -Os -fPIC -ffreestanding -fno-builtin -fno-stack-protector -fno-asynchronous-unwind-tables -fvisibility=hidden $< -o $@
build/live_trace.o: src/live_trace.c src/live_bridge.h
	$(CC) -c -Os -fPIC -ffreestanding -fno-builtin -fno-stack-protector -fno-asynchronous-unwind-tables -fvisibility=hidden -mgeneral-regs-only $< -o $@
build/live_boot.elf: build/live_boot.o src/live_bridge.ld
	$(LD) --static -e live_boot_entry -T src/live_bridge.ld $< -o $@
build/live_bridge.elf: build/live_bridge.o build/live_trace.o src/live_bridge.ld
	$(LD) --static -e live_frame -T src/live_bridge.ld build/live_bridge.o build/live_trace.o -o $@
build/live_%.elf: build/live_%.o src/live_bridge.ld
	$(LD) --static -e live_frame -T src/live_bridge.ld $< -o $@
build/live_%.bin: build/live_%.elf
	$(OBJCOPY) -O binary --only-section=.blob $< $@
build/wheel_patch.o: src/wheel_patch.c src/wheel_patch.h src/menu_runtime.h src/hud_tree.h src/live_bridge.h
	$(CC) -c -Os -fPIC -ffreestanding -fno-builtin -fno-stack-protector -fno-asynchronous-unwind-tables -fvisibility=hidden $< -o $@
build/wheel_patch.elf: build/wheel_patch.o src/live_bridge.ld
	$(LD) --static -e wheel_frame -T src/live_bridge.ld $< -o $@
build/wheel_patch.bin: build/wheel_patch.elf
	$(OBJCOPY) -O binary --only-section=.blob $< $@
build/live_blob.h: build/wheel_patch.bin build/wheel_patch.elf build/live_boot.bin build/live_bridge.bin build/live_boot.elf build/live_bridge.elf build_live_bridge.py src/live_trace.c
	python3 build_live_bridge.py $(NM)
build/event_hook.o: src/event_hook.S src/event_hook.h
	$(CC) -c -Isrc $< -o $@
build/event_hook.elf: build/event_hook.o src/event_hook.ld
	$(LD) --static -T src/event_hook.ld $< -o $@
build/event_hook.bin: build/event_hook.elf
	$(OBJCOPY) -O binary --only-section=.blob $< $@
build/event_hook_blob.h: build/event_hook.bin build/event_hook.elf build_event_hook.py src/event_hook.h
	python3 build_event_hook.py $(NM)
build/career_hook.o: src/career_hook.c src/career_hook.h
	$(CC) -c -Oz -std=c11 -Wall -Wextra -Werror -fPIC -ffreestanding -fno-builtin -fno-jump-tables -fno-omit-frame-pointer -fno-stack-protector -fno-asynchronous-unwind-tables -fvisibility=hidden -mgeneral-regs-only $< -o $@
build/career_hook.elf: build/career_hook.o src/career_hook.ld
	$(LD) --static -e career_load -T src/career_hook.ld $< -o $@
build/career_hook_blob.h: build/career_hook.elf build_career_hook.py src/career_hook.h
	python3 build_career_hook.py $(NM)
SOURCES = src/main.c src/title.c src/overlay.c src/program.c build/clean_program.c src/cleaner.c src/sha256.c build/clean_files.c src/config.c src/engine.c src/mods.c src/takeover.c src/career.c src/career_convert.c src/career_files.c src/career_known.c src/career_backup.c src/career_import.c src/career_jobs.c src/save_image.c src/career_start.c src/dealers.c src/startup.c src/report.c src/kernel_access.c src/kstuff.c
INPUTS = Makefile $(SOURCES) src/title.h src/overlay.h src/program.h src/mounts.h src/cleaner.h src/sha256.h src/dealers.h src/startup.h src/report.h build/log_lines.h src/career_hook.h src/career_start.h build/career_hook_blob.h src/config.h src/paths.h src/takeover.h src/career.h src/career_convert.h src/known_cars.h src/career_files.h src/career_known.h src/career_backup.h src/career_import.h src/career_jobs.h src/form.h src/save_image.h src/kernel_access.h src/kstuff.h tools/check_kernel_calls.py src/wheel_patch.h src/mods.h src/event_hook.h src/engine.h src/engine_diagnostics.h src/live_bridge.h src/hud_tree.h build/assets.h build/page.h build/race_menu_groups.h build/hook_blob.h build/live_blob.h build/event_hook_blob.h build/balance.h build/notify.o build/start.o build/run_start
# build-id: the same source gives the same file (the SDK's default is a random number)
LIBS = -lSceSystemService -lSceUserService -lSceFsInternalForVsh -Wl,--build-id=sha1
# The SDK functions that share one pipe. Our objects call the locked_ ones of
# src/kernel_access.c instead; the SDK's own code must not (see there).
KERNEL_CALLS = kernel_copyin kernel_copyout kernel_getlong kernel_get_proc kernel_get_vmem_protection \
	kernel_mprotect kernel_dynlib_dlsym mdbg_copyout dlopen dlsym
LOCK_CALLS = $(OBJCOPY) $(foreach f,$(KERNEL_CALLS),--redefine-sym $(f)=locked_$(f))
# Compiles with the given flags, links, checks the calls and runs the way to main.
define payload
	rm -rf $(1).objects && mkdir -p $(1).objects
	for source in $(SOURCES); do object=$(1).objects/$$(basename $$source .c).o; \
		$(CC) $(CFLAGS) $(2) -DPS5 -c $$source -o $$object || exit 1; \
		test $$source = src/kernel_access.c || $(LOCK_CALLS) $$object || exit 1; done
	$(CC) $(1).objects/*.o build/notify.o build/start.o $(LIBS) -Wl,-e,payload_start -Wl,-Map=$(1).map -o $(1)
	python3 tools/check_kernel_calls.py $(1) $(1).map
	build/run_start $(1)
endef
# Runs a payload's real start code up to main, and the way out, on this machine
build/run_start: tests/run_start.c
	gcc -std=gnu11 -O1 -g -Wall -Wextra -Werror $< -o $@
build/gt7-ee.elf: $(INPUTS)
	$(call payload,$@,$(DEVELOPMENT_CFLAGS))
# Preview of the web interface on this machine: build/gt7-ee-host <folder> <port>
host: build/assets.h build/page.h build/balance.h build/career_hook_blob.h build/log_lines.h
	gcc $(CFLAGS) -Wno-unused-variable -Wno-unused-function -D_GNU_SOURCE src/main.c src/title.c src/config.c src/mods.c src/career_start.c src/report.c -lpthread -o build/gt7-ee-host
build/gt7-ee-live-test.elf: $(INPUTS)
	$(call payload,$@,$(DEVELOPMENT_CFLAGS) -Wno-unused-function -DGT7_LIVE_TEST -DPORT=7212)
release: $(INPUTS)
	$(call payload,build/gt7-ee.elf,)
TEST_CFLAGS = -std=c11 -O1 -g -Wall -Wextra -Werror -D_GNU_SOURCE -Ibuild -Isrc -fsanitize=address,undefined
# Host tests that need no game files.
test: test-settings test-downshift test-dealers test-report test-read-report test-mods test-startup test-career-start test-convert test-saves test-title test-overlay test-main test-clean-files test-save-image test-kernel-access test-http
# The tool that reads a pasted report
test-read-report:
	python3 tests/test_read_report.py
# The file cleaner of the payload, with made-up files
test-clean-files: build/clean_files.c
	gcc $(TEST_CFLAGS) -Itests/ps5 -Ivendor/notify -DCAREER_TEST -DCLEANER_POLL=2000 -DCLEANER_SETTLE=0 -DCLEANER_APPEAR=300 -DCLEANER_OPEN=400 -DCHUNK=65536u -DSYSTEM_ROOT='"build/clean-test"' -DDATA_DIR='"build/clean-test/data/gt7-ee"' \
		tests/test_clean_files.c src/cleaner.c src/sha256.c src/career_files.c src/overlay.c src/program.c -lpthread -o build/test_clean_files
	build/test_clean_files
	gcc $(TEST_CFLAGS) -DTABLE tests/test_clean_files.c build/clean_files.c src/sha256.c -o build/test_clean_table
	build/test_clean_table
# The web server on this machine
test-http: host
	python3 tests/test_http.py
test-settings: build/assets.h build/balance.h build/career_hook_blob.h
	gcc $(TEST_CFLAGS) tests/test_settings.c src/config.c src/takeover.c -lpthread -o build/test_settings
	build/test_settings
# The patch bytes of Downshift at any speed, run on made-up cars
test-downshift: build/assets.h build/career_hook_blob.h
	gcc $(TEST_CFLAGS) tests/test_downshift.c src/config.c -lpthread -o build/test_downshift
	build/test_downshift
# The prices in the patch, and what becomes of the list a console already has
test-dealers: build/assets.h build/career_hook_blob.h
	python3 tools/dealers.py --check
	gcc $(TEST_CFLAGS) -DDEALERS_FILE='"build/dealers/shop_catalog_1710.json"' -DDEALERS_SANDBOX='"build/dealers/sandbox"' \
		tests/dealers_once.c src/dealers.c src/config.c src/title.c -Wl,--wrap=unlink,--wrap=rename,--wrap=write,--wrap=stat -lpthread -o build/test_dealers
	python3 tests/test_dealers.py
test-report: build/assets.h build/log_lines.h build/career_hook_blob.h
	gcc $(TEST_CFLAGS) tests/test_report.c src/report.c src/config.c src/career_start.c src/title.c -lpthread -o build/test_report
	build/test_report
test-mods: build/assets.h build/balance.h build/career_hook_blob.h
	gcc $(TEST_CFLAGS) -Wno-unused-variable -Wno-unused-function tests/test_mods.c -lpthread -o build/test_mods
	build/test_mods
test-startup: build/assets.h
	gcc $(TEST_CFLAGS) tests/test_startup.c src/startup.c -Wl,--wrap=usleep -o build/test_startup
	build/test_startup
test-career-start: build/assets.h build/balance.h build/career_hook_blob.h
	gcc $(TEST_CFLAGS) tests/test_career_start.c src/career_start.c src/title.c -lpthread -o build/test_career_start
	build/test_career_start
test-saves: build/assets.h build/balance.h build/career_hook_blob.h
	for copy in USUAL EUROPE; do gcc $(TEST_CFLAGS) -Ivendor/notify -D$$copy -DCAREER_TEST -DCAREER_SECOND=200 -DPOLL_MICROSECONDS=2000 -DDATA_DIR='"build/saves-test/data"' -DUSER_HOME='"build/saves-test/home"' \
		tests/test_saves.c src/career.c src/career_convert.c src/career_files.c src/career_known.c src/career_backup.c src/career_import.c src/career_jobs.c src/career_start.c src/title.c -lpthread -o build/test_saves && \
	build/test_saves || exit 1; done
# A newer GT7's career for 1.71, with made-up careers
test-convert:
	gcc $(TEST_CFLAGS) tests/test_convert.c src/career.c src/career_convert.c -o build/test_convert
	build/test_convert
# Which copy of GT7 the payload works with
test-title:
	gcc $(TEST_CFLAGS) -DSYSTEM_ROOT='"build/title-test"' tests/test_title.c src/title.c -o build/test_title
	build/test_title
# An eboot.bin of GT7 in a backports folder
test-overlay:
	gcc $(TEST_CFLAGS) -Itests/ps5 -DSYSTEM_ROOT='"build/overlay-test"' -DPAGE_WAIT=1000 -DSTART_WAIT=2000 -Wl,--wrap=stat tests/test_overlay.c src/overlay.c src/program.c -lpthread -o build/test_overlay
	build/test_overlay
# main.c as in the payload, with a launch engine that only counts
test-main: build/clean_files.c build/assets.h build/page.h build/balance.h build/career_hook_blob.h build/race_menu_groups.h
	gcc $(TEST_CFLAGS) -Wno-unused-variable -Wno-unused-function -Itests/ps5 -Ivendor/notify -DPS5 -DDATA_DIR='"build/main-test/data/gt7-ee"' -DSYSTEM_ROOT='"build/main-test"' -DPAGE_WAIT=500 -DSTART_WAIT=1500 -DCAREER_TEST -DCLEANER_APPEAR=500 -DCLEANER_OPEN=500 \
		tests/test_main.c src/title.c src/dealers.c src/overlay.c src/program.c src/config.c src/cleaner.c src/sha256.c build/clean_files.c src/career_files.c -lpthread -o build/test_main
	build/test_main
test-save-image:
	gcc $(TEST_CFLAGS) -DDATA_DIR='"/tmp/gt7ee-image"' tests/test_save_image.c src/title.c -o build/test_save_image
	build/test_save_image
# The launch engine beside every other thread, on a stand-in of the SDK
TEST_BLOBS = build/assets.h build/balance.h build/career_hook_blob.h build/hook_blob.h build/live_blob.h build/event_hook_blob.h
test-kernel-access: $(TEST_BLOBS) tests/hook_tests.h
	rm -rf build/kernel_access.objects && mkdir -p build/kernel_access.objects
	for source in tests/test_kernel_access.c tests/fake_sdk.c src/kernel_access.c src/career_start.c src/dealers.c src/config.c src/mods.c src/title.c src/overlay.c src/program.c; do \
		object=build/kernel_access.objects/$$(basename $$source .c).o; \
		gcc $(TEST_CFLAGS) -Wno-unused-function -Itests/ps5 -Ivendor/notify -DPS5 -DDATA_DIR='"build"' -DDEALERS_FILE='"build/shop_catalog.json"' -DDEALERS_SANDBOX='"build/sandbox"' -DSYSTEM_ROOT='"build/overlay"' -c $$source -o $$object || exit 1; \
		case $$source in */kernel_access.c|*/fake_sdk.c) ;; *) $(LOCK_CALLS) $$object || exit 1;; esac; done
	gcc $(TEST_CFLAGS) build/kernel_access.objects/*.o \
		$(foreach f,ptrace waitpid patch_site_ready patch_site_clean pthread_mutex_lock usleep sleep select,-Wl,--wrap=$(f)) -lpthread -o build/test_kernel_access
	build/test_kernel_access
# Every patch site against the clean game: make test-sites ELF=<eboot.elf of PPSA01317 01.710.000>
test-sites: build/assets.h build/career_hook_blob.h build/clean_program.c
	gcc $(TEST_CFLAGS) tests/test_sites.c src/config.c src/program.c build/clean_program.c -lpthread -o build/test_sites
	build/test_sites $(ELF)
# The career check and the writing of the dealers' list on an emulated CPU, inside the patched game image (needs unicorn and capstone; run make first)
test-career-hook:
	python3 tests/career_hook_emu.py $(ELF)
	python3 tests/dealers_emu.py $(ELF)
# The page in a browser, needs node, playwright-core and BROWSER=<path of a Chromium browser>
test-page:
	python3 generate.py --page
	python3 generate.py --race-menu
	node tests/test_page.js
# The web page's file cleaner, with made-up files (needs node)
test-cleaner:
	node tests/test_cleaner.js
# Host test of the career merge, against decrypted saves:
# make test-career MEMORY=memory.dat OFFLINE=gt7save.bin [EXPECTED=gt7save.bin]
test-career: tests/test_career.c src/career.c src/career.h
	gcc -std=c11 -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined tests/test_career.c src/career.c -o build/test_career
	build/test_career $(MEMORY) $(OFFLINE) $(EXPECTED)
diagnostic: all
.PHONY: all host release diagnostic test test-downshift test-dealers test-report test-read-report test-sites test-career-hook test-cleaner test-page test-settings test-mods test-career-start test-convert test-saves test-title test-overlay test-main test-clean-files test-save-image test-career test-kernel-access test-startup test-http
