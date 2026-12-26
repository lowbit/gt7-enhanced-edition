# Third-party notices

GT7 Enhanced Edition includes or derives from the following work:

- **GT7Patcher** by jimnastic89, from `jimnastic89/gt7patcher` commit `f2df70a`, licensed under GPL-3.0-only. GT7 Enhanced Edition is a modified version of it: changed by lowbit between 23 November and 26 December 2026. The history of GT7Patcher up to that commit is kept in this repository.
- **GT7 patch definitions** were released without naming an author. They are based on earlier offline-patch work by High-Speed007 and PSVIETHOA, with testing credited to Dr.Yenyen. These credits are retained here and in generated patch snapshots. No explicit software license or redistribution terms accompanied the patch XML available to this project.
- **elfldr notification helper** by John Törnblom, from `ps5-payload-dev/elfldr` commit `02cfe91eb3f9697787460ad77d73ff951f801f50`. The retained files are in `vendor/notify` and are licensed under GPL-3.0-or-later; the corresponding license is in `vendor/notify/LICENSE`.
- **Physical-memory write method** adapted and substantially modified from `shared/proc_rw.c` in `illusionyy/ps-patch-system` commit `e6da6e4d9c5954ee848b24ea211dd8ba706621c7`. It is licensed under Apache-2.0; the license is in `vendor/ps-patch-system-LICENSE`. The upstream repository contains no `NOTICE` file.
- **PS5 12.00-14.42 ShellCore shortcut offsets** derived from ShadowMountPlus by drakmor, commit `c08e20775528a309be078f600ff9e2dff3014403`, for 14.00 and newer commit `575794f14c99b9053d488e8f9fb6dd7a11715957`, licensed under GPL-3.0.
- **Call to kstuff** in `src/kstuff.c` (the numbers, the registers and the question whether kstuff is there) follows `src/sm_kstuff.c` of ShadowMountPlus by drakmor, commit `a57696a512354469f65f1c83965c49a13ed68872`, licensed under GPL-3.0. Locking the pages of a hook in the process it is in, so that they are not dropped, was learned from the same project (commit `5d4f48c`) and from kstuff-ng by EchoStretch and drakmor.
- **Fixes reported to GT7Patcher:** the save icon fix in `patches/offline_mode.S` by huntyh (issue 15), the network waits in `src/config.c` by neonoxd (issue 14, `neonoxd/gt7patcher`, GPL-3.0-only), the size and hash of a second patched `eboot.bin` in `data/cleaner.json` by strongt1me (issue 8), and the places in the game for the screen shape (`src/config.c`) and the free camera in photo mode (`patches/free_photo_camera.S`) by PopperTop (GBAtemp, thread 685602, posts of 30 October and 1 November 2026).
- **Mounting of save images** in `src/save_image.c` follows the method of Garlic SaveMgr by earthonion.
- **Race times and difficulty** in `data/world_circuits.json` come from the community event lists at [gtplus.app](https://gtplus.app/gt7/events) and the [Gran Turismo Wiki](https://gran-turismo.fandom.com/wiki/World_Circuits) on Fandom, whose text is licensed under [CC BY-SA 3.0](https://creativecommons.org/licenses/by-sa/3.0/). Taken over were facts about each event: name, track, race time, PP limit and difficulty.
- **Dealer prices** in `data/dealers.json` come from the day by day list in `ddm999/gt7info` commit `b0501722316272add3af81fc1474073f4458d33a`, Copyright 2022 Daniel Lee / @ddm999, licensed under MIT No Attribution (MIT-0). The cars, colours and mileage of the list in `patches/offline_mode.S` are those of the offline patch named above.
- **Coastlines** in `data/maps.json` are made from Natural Earth's 1:50m and 1:110m land polygons, which are in the public domain.
- **Flags** in `web/flags.png` are small pictures made from flag-icons 7.9.0 by Panayiotis Lipiridis, licensed under the MIT License; the license is in `vendor/flag-icons/LICENSE`.
- **Titillium Web** in `web/fonts` (three weights, reduced to the characters of the page), copyright by Accademia di Belle Arti di Urbino and students of MA course of Visual design, licensed under the SIL Open Font License 1.1; the license is in `web/fonts/OFL.txt`.

The pictures in `docs/images` show Gran Turismo 7. The game's part of them belongs to Sony Interactive Entertainment and Polyphony Digital and is not covered by this project's license.

Exact source references are recorded in `vendor/provenance.json`.
