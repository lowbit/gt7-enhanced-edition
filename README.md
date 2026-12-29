# GT7 Enhanced Edition

Play Gran Turismo 7 offline on a jailbroken PS5, with the career you built online. One payload patches the game while it
starts, the game files stay as they are.

![GT7 asks at its start: Import or New career. Import is pressed, and the world map opens with the online career](docs/images/question.gif)

- **Offline play** with saving, without PSN.
- **Your online career in the offline game, with one press:** at its first offline start GT7 itself asks. Choose **Import**
  and play on with your garage, credits and progress. No PC and no save tool needed.
- **Automatic backups** of the offline save, and a way back to the online one.
- **Fairer prizes:** 232 of the 272 World Circuits races pay more, none pays less. Used and legend cars cost what they
  cost online.
- **A page for all settings,** on the PS5 with the controller, or on a phone or PC.

There is no credit editor. Two options that are off by default unlock add-ons of the PlayStation Store: one with cars, one
with events. Both say so before you switch them on.

## What you need

- A jailbroken PS5 with one of these firmwares. Does it work on yours, or not? A
  [report](docs/help.md#report-a-problem) is welcome either way.

  | Firmware | What is known |
  |---|---|
  | 13.00 | Tested up to 1.2.0, with `PPSA01317` and kstuff-ng 1.05 |
  | 13.60 | Players have 1.1.0 running, with `PPSA01317` from disc and from the PlayStation Store, and with `PPSA01316` |
  | 13.42 | A player has 1.1.0 running, on a PS5 Pro |
  | 12.00 to 12.70, 13.20, 13.40 | Should work, not tested |
  | 9.60 to 11.60 | Nobody has tried it yet |
  | 14.10 | A player has 1.1.1 running, with an unmodified dump of `PPSA01316` |
  | 14.23 | A player has 1.1.1 running, with `PPSA01316` |
  | 14.40 | A player has GT7 and an offline career running, with `PPSA01317`. Racing and saving are not reported yet |
  | 14.42 | A player has 1.1.1 running, with a cleaned `PPSA01317` package: races, saving and Balance work |
  | 14.00 | A player says that it works, with PS VR2, too |
  | 14.20, 14.22 | Nobody has tried it yet |

  On firmware 14 Race Display, More wheel offsets and Flag may be left out, and the file cleaner needs a PC. Below 13.00 the
  `eboot.bin` has to be in the game itself, see below. kstuff-lite 1.11 should work, but is not tested.
- Gran Turismo 7 **version `01.710.000`**, as `PPSA01317` or `PPSA01316`. Do not update the game: 1.72 and later are not supported.
  A career from an online save of 1.72 or 1.73 can be brought over, see below.
  Press Options on the game, then **Information**: it has to say 1.710.000. The PS5 does not show the title ID there. Look
  at the name of the package or game folder you installed: it is usually in it. `PPSA01316` works
  for players on 13.60, 14.10 and 14.23, but is not tested here: a report helps.
- An original copy, from disc or from the PlayStation Store, works as it is, with 1.0.1 or newer, up to firmware 13.60.
  **On firmware 14 the PS5 can lock such a copy,** as seen with one from disc: GT7 EE leaves a locked copy alone, and a
  message says so. A dump of the game works there.
- If your copy already has another GT7 mod in its files, made by someone else, [clean it](docs/help.md#clean-older-game-files) first,
  right on the PS5 with ShadowMountPlus on firmware 13.00 to 13.60, or on a PC.
- **The `eboot.bin` has to be in the game itself,** in the package or the game folder, not in a `backports` folder of
  ShadowMountPlus or Kraken Mount. On firmware 10.20 a PS5 switched itself off with a clean one there and patches on top, so
  below 13.00 GT7 then starts without patches. From 13.00 on a clean one or an original copy's may be
  there, another one (a **backport** for older firmware) may not.

It checks the game at every start. When a place it looks at does not hold the game's own bytes, GT7 is closed a few
seconds after its start, and a notification says so. The reason can be another GT7 mod in the files, made by someone else, and such a mod can empty your online career.

## New in 1.2.0

- **The career of a newer GT7** (1.72 or 1.73) can be brought into the offline game of 1.71: cars with their parts, tuning
  sheets and paint, credits, menu books, results and licences. Start a new career, go to the world map, close GT7, then
  import on the page. Cars and menu books that 1.71 does not have stay out, and the collector level ends at 70. The page
  says before the import how many cars come over. Your online save is not changed, and **Undo the import** is there. It is
  new: look at your cars after it. A part that only the newer GT7 has may be missing or wrong. The layout is known from a
  save of 1.73; no real save of 1.72 has been tried yet. [More on it](docs/saves.md#the-career-of-a-newer-gt7).
- **Paint and wheels stay with their cars.** After restoring an older backup, or after an import when cars had been sold
  offline, cars could get the paint and wheels of another car. The offline game now uses its own, and the import on the page
  gives such cars their old look back, or a plain one.
- When GT7 cannot use saves at all (0x809f0001), the page says what is most likely missing in the copy of the game.
- The Power Pack option does not bring credits: the text was wrong.

## New in 1.1.2

- **An online save of a newer GT7** (1.72 or later) is not offered at the start of GT7 any more and not imported: GT7 1.71
  cannot read it and crashed. The career in it stays as it is, and a notification says why. When a newer GT7 also changed
  driver, styles or liveries, they are left out while you play offline, and nothing is written over them.

## New in 1.1.1

- **Firmware 14:** 1.1.0 could not set itself up on 14.40, this version can. The PS5 can keep a copy of GT7 locked there:
  then a message says so, and GT7 runs unchanged.
- **An online save that broke off,** so that its end is missing, is not offered at the start of GT7 any more and not
  imported. The career in it stays as it is, and a notification says why. A few breaks
  [cannot be seen](docs/saves.md#no-offline-career-yet-gt7-asks).
- **The file cleaner knows one more changed copy** of `PPSA01317`, the one from
  [issue 7](https://github.com/lowbit/gt7-enhanced-edition/issues/7). When it does not know one, it says so plainly.
- **Cleaning the files on the PS5:** a notification comes, too, when the files were clean already.

## New in 1.1.0

- **Downshift at any speed:** an option in Extras, off by default.
- **A copy with another GT7 mod in its files can be cleaned right on the PS5,** without a PC: `PPSA01317` on firmware 13.00 to 13.60, with
  ShadowMountPlus. It does not know every such copy yet: then it changes nothing.
- **A GT7 with another mod in its files, made by someone else, is closed** a few seconds after its start. 1.0.1 let it run without patches, and
  such a mod can empty your online career.
- **An `eboot.bin` in a `backports` folder** can keep the patches out now: below firmware 13.00 any, from 13.00 on one that
  is neither clean nor an original copy's.
- **Firmware 9.60 to 11.60, firmware 14 and `PPSA01316`** are new.

GT7 was fine with 1.0.1, and now it is closed or starts without patches?
[What the update can change](docs/help.md#after-the-update-to-110).

## Install

Did you use GT7Patcher? Read [Coming from GT7Patcher](#coming-from-gt7patcher) first.

1. Get it in [PS5 Payload Manager](https://github.com/itsPLK/ps5-payload-manager). Addresses can only be typed in on a
   phone or PC, so open `http://<PS5 address>:8084` there:
   - **Settings**, **Payload Sources**: turn on **Multiple Payload Sources**, then open **Manage Sources**.
   - **Add Source**, and paste this address:

     ```
     https://github.com/lowbit/gt7-enhanced-edition/releases/latest/download/payloads.json
     ```
   - **Get Payloads**, **GT7 Enhanced Edition**, **Install**.
   - **Autoload**: add it to the list **after kstuff**.
2. Load it: tap it on the **Dashboard**, or restart the console and let the autoload do it.
3. Wait for the notification "GT7 EE is ready".
4. Start GT7, from the home screen or from the page. A notification says that the patches went in. A start from the page
   on the PS5 leaves the page over the game: press Circle once to go to GT7.

**By hand instead of step 1:** download `gt7-ee.elf` from the
[latest release](https://github.com/lowbit/gt7-enhanced-edition/releases/latest), upload it under **Get Payloads** and add
it to the autoload list after kstuff. Any other PS5 ELF loader works, too: load it after every restart of the console.

**Have an online career? Load this payload before the first offline start.** In a test on a PS5, a build with the
Offline Mode of GT7Patcher 0.41 emptied the online career on the console at the first offline start, and the PS5's own copy
of it, too. This payload copies the online save before anything else.

The page is the **GT7 Enhanced Edition** shortcut in the Media tab, or `http://<PS5 address>:7210/` on a phone or PC. Use the
PS5's IP address, not a name your router gave it: names are refused, so that no other website can pass itself off as this
page. Anyone on your home network can open it. Do not make port 7210 reachable from the internet.

![The page: every area is a place on a circuit](docs/images/page.gif)

The payload has to be loaded before GT7 starts. Settings apply at the next start of GT7. Do not run another GT7 patch
payload or ps-patch-system at the same time.

It never sends your saves, your game or anything about you. The only thing it looks up by itself is whether GitHub has a
newer version.

## Update, go back, remove

"Restart" always means a real one here: **Restart PS5** in the power menu, then the jailbreak again.

- **Update:** with the source, press **Update** under **Get Payloads** when Payload Manager shows a new version. It keeps
  its place in the autoload list. By hand, upload the new `gt7-ee.elf` over the old one. Then restart the console: until
  then the old version runs on. Settings, saves and backups stay.
- **From an upload to the source:** Payload Manager keeps the two apart, and the source does not update an uploaded file.
  Install it from the source, put that one into the autoload list, and remove the uploaded `gt7-ee.elf`. Only one can run.
- **Go back to the online save:** close GT7, open **Save Data** on the page, choose **Go back to the online save**. The
  offline career becomes a backup. [More about it](docs/saves.md#back-to-the-online-save).
- **Remove:** go back to the online save first, if you want it as it was. Then take `gt7-ee.elf` out of the autoload,
  restart the console and delete the icon on the home screen. Settings and backups stay in `/data/gt7-ee/` until you
  delete that folder. An offline career that is still there needs this payload to be played.

## Coming from GT7Patcher

1. Take GT7Patcher out of the autoload.
2. **Restart the console.** Never load this payload while GT7Patcher is loaded, or was since the last restart: the PS5 can
   crash and switch itself off.
3. Load this payload as described above.

**Your offline career stays as it is:** it is the same save, and you play on with it. Used and legend cars cost more from
then on, see [Car dealers](#car-dealers).

At its first start this payload takes over the settings, Balance values and save backups from `/data/gt7p/` into
`/data/gt7-ee/`, and renames the shortcut. It reads the settings of GT7Patcher 0.40 and newer; set up older ones again.

Not in this edition: the credit editor, Debug Settings and Debug Environment.

## Features

| Feature | Default | What it does |
|---|---|---|
| Offline Mode | On | Play without PSN, with a save of its own. Includes a fix for a crash while saving and shorter waits for failed downloads. Real prices at the [car dealers](#car-dealers), Brand Central without invitations |
| Balance | On | Fairer World Circuits prizes, roulette tickets and custom race pay, see [below](#balance) |
| Save Data | | Brings your online career into the offline game, with automatic backups and a way back, see [below](#save-data) |
| Skip the opening movie | On | Hold Circle to skip the long opening movie. It can play again at later starts |
| Right time in the game | On | The world map clock follows the PS5's clock |
| Race Display | Off | Show or hide single items while driving, in the game or on the page |
| Car DLC | Off | Puts the cars that are add-ons of the PlayStation Store into your garage, 37 cars in a test. GT7 saves them, and turning it off again may not take them out: make a backup first, the page offers it. Leaves out Race Display, More wheel offsets and Flag, which need the same place in the game |
| Power Pack | Off | Unlocks Sony's paid add-on: about 50 more events with qualifying and 24 hour races. In the game it opens after Menu Book 9 |
| More wheel offsets | Off | More wheel offsets in GT Auto, front and rear on their own |
| Downshift at any speed | Off | With manual gears. The car rolls without engine braking until it is slow enough for that gear |
| Quick dealer rotation | Off | The used and legend car dealers change every minute. Needs Offline Mode |
| No short jingles | Off | No short tunes at the race start, the finish and a car purchase |
| Free camera in replays | Off | Photo mode's camera moves freely in replays, with adjustable speed |
| Language, units, flag | Off | Set them apart from the console's region |
| Screen shape | Off | Experimental, for screens that are not 16:9 |

<table>
  <tr>
    <td><img src="docs/images/high-speed-ring.jpg" alt="High Speed Ring in GT7: GT Cup Gr.4 pays up to 68,000 Cr"><br>World Circuits prizes in GT7</td>
    <td><img src="docs/images/world-circuits.jpg" alt="The circuits of Europe on the page, with the prizes of the Nürburgring"><br>Every circuit and its prizes on the page</td>
  </tr>
  <tr>
    <td><img src="docs/images/dealer.jpg" alt="A used Lamborghini Murciélago for 345,300 Cr"><br>A used car at its online price</td>
    <td><img src="docs/images/race-display.jpg" alt="Race Display on the page, with a picture of where each part is"><br>Race Display, part by part</td>
  </tr>
</table>

## Save Data

The online game keeps a full copy of your career on the console, in each user's `sce_sdmemory` save. Offline Mode has a save
of its own, and that copy can be brought into it. The online save has to be from this console; saves of another one cannot
be opened.

- **No offline career yet:** GT7 asks at its start, **Import** or **New career**. You can still import later.
- **You already play offline:** close GT7, open **Save Data**, choose **Import online career** and hold the button. This
  **replaces the offline career**, which is backed up first. **Undo the import** brings it back.
- **Backups:** each time you close GT7, the offline save is backed up if it changed. The last 10 are kept, those made by
  hand and before an import, a restore or going back stay until you delete them.
- The online career stays in the online save. Offline play only changes two records there, driver and styles, and a copy
  from before the first offline start is kept.
- **Do not delete the data of GT7 in the PS5 settings:** your online career may go with it.
- **Another save tool** only after a restart of the PS5 without GT7 EE loaded: on a PS5 where GT7 EE had run, the console
  switched itself off twice when a save tool was loaded. The cause is not known.

[docs/saves.md](docs/saves.md) has the details: restoring, the way back to the online save, and what to do when a save
cannot be loaded.

## Balance

- **World Circuits:** 1st place pays at least 10,000 Cr per minute of racing, 1.5 times that for hard and 2 times for
  very hard races. No prize goes down; 232 of the 272 races pay more. The other places keep their share of the 1st prize.
- **Roulette tickets, 1 to 6 star:** the smallest prize comes less often, credit prizes are larger, cars more likely.
- **Custom and arcade races:** pay rate 1.5 instead of 0.6.

![GT Cup Gr.4 at High Speed Ring: a prize set on the page and put back to 68,000 Cr, then the same race in GT7](docs/images/prize.gif)

Balance does not touch the car dealers. [docs/balance.md](docs/balance.md) lists every change.

Every value can be set to your own, or back to the game's, for each race, ticket and mode. Your values have limits, so
that a race stays a race and not a cash machine:

| Value | From | To |
|---|---|---|
| Custom and arcade pay rate | 0.6, the game's | 3.0 |
| World Circuits 1st prize | the game's | 2 times Balance (2 times the game's where Balance changes nothing) |
| Ticket credit prizes | 1 | 2 times Balance |
| Odds of a ticket prize | 0 | 2 times Balance. The smallest credit prize takes what is left of 100% |

A value beyond a limit is set to the limit. The values are stored in `/data/gt7-ee/mods.json`, and `mods.log` next to it
says what was changed. Pay rates and tickets reach a running game within a few seconds, World Circuits prizes when you
next open the race.

## Car dealers

Offline Mode brings its own list of used and legend cars, because the online one comes from the servers. Each car in it
costs what players last paid for it online, as of 23 December 2026, and Brand Central, at the game's own prices, needs no
invitations. [docs/dealers.md](docs/dealers.md) has examples.

The list in the offline patch this is based on, also used by GT7Patcher, was cheaper. If you have it on your console, it
is replaced when you start GT7 with Offline Mode on. The list is `/data/gt7offline/shop_catalog_1710.json`. One that you
changed yourself is kept, and one that GT7 cannot read is passed over: the dealers then have the usual cars.

Used car dealer empty, "Failed to get sales list"? That is version 1.0.0 without ShadowMountPlus 1.7 beta 4 or newer.
Take 1.0.1 or newer, it does not need ShadowMountPlus.

Offline, GT7 does not let you sell cars, only discard them.

## When something goes wrong

- Close GT7 and start it again. When that does not help, restart the console.
- **"Restart the PS5 now. Until then start no game, no app and no payload":** do just that. Nothing is lost.
- "GT7's eboot.bin is in a backports folder", or "A backports folder has an eboot.bin that GT7 EE does not know": see
  [help](docs/help.md#an-ebootbin-in-a-backports-folder).
- "This GT7 is not the copy that GT7 EE knows": it was closed to protect your online career.
  [What to do](docs/help.md#this-gt7-is-not-the-copy-that-gt7-ee-knows). With another GT7 mod in the files: **Start
  GT7** on the page, then **Clean the files**.
- "GT7 runs without patches": the notification and the page name the patch and the reason.
- "Something else handles the start of games", or port 7210 is in use: another patch payload is loaded, or was. Restart the
  console and load only this one.

[docs/help.md](docs/help.md) has the other messages, and how to [report a problem](docs/help.md#report-a-problem).

## Build

```sh
docker build -t gt7-ee-build tools/docker
docker run --rm -v "$PWD:/src" gt7-ee-build make release     # build/gt7-ee.elf
```

Without Docker it takes clang 22 and the PS5 payload SDK v0.42 with a newer start code. [docs/build.md](docs/build.md) has
that, the tests and the tools.

## License and credits

GPL-3.0-only, see [LICENSE](LICENSE).

GT7 Enhanced Edition grew out of [GT7Patcher](https://github.com/jimnastic89/gt7patcher) by jimnastic89. It is a modified
version, made by lowbit from commit `f2df70a` between 23 November and 26 December 2026. Support jimnastic89 on
[GitHub Sponsors](https://github.com/sponsors/jimnastic89) or [Ko-fi](https://ko-fi.com/C7F829U518). The offline patches
build on work by High-Speed007 and PSVIETHOA, tested by Dr.Yenyen.

Moving an online career into the offline game was worked out for this project and first added to GT7Patcher. This edition
goes its own way from there, without a credit editor: credits typed in by hand are fun for an evening and spoil the game
after that. Instead, races and tickets pay what they are worth, so collecting cars by driving is fun again.

- **Fixes and finds:** huntyh (the save crash, [issue 15](https://github.com/jimnastic89/gt7patcher/issues/15)), neonoxd
  (shorter network waits, [issue 14](https://github.com/jimnastic89/gt7patcher/issues/14)), strongt1me (a second kind of
  patched `eboot.bin` for the file cleaner, [issue 8](https://github.com/jimnastic89/gt7patcher/issues/8)), PopperTop
  (screen shape and the free camera), WonderWerks and dougheater (original copies from disc and store,
  [issue 3](https://github.com/lowbit/gt7-enhanced-edition/issues/3)).
- **Methods and tools:** illusionyy (ps-patch-system), drakmor (ShadowMountPlus), John Törnblom (elfldr), earthonion
  (Garlic SaveMgr).
- **Race times and difficulty:** [gtplus.app](https://gtplus.app/gt7/events) and the
  [Gran Turismo Wiki](https://gran-turismo.fandom.com/wiki/World_Circuits).
- **Dealer prices:** [gt7info](https://github.com/ddm999/gt7info) by ddm999.
- **Maps, flags and font:** [Natural Earth](https://www.naturalearthdata.com/), flag-icons by Panayiotis Lipiridis,
  Titillium Web.

The patch definitions were released without naming an author, and without a license of their own. Full notices and the
licenses of the parts used are in [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md) and `vendor/`.

Not affiliated with Sony Interactive Entertainment or Polyphony Digital.
