# When something goes wrong

- "GT7 was closed because its patches went in only in part": start it again.
- "This GT7 is not the copy that GT7 EE knows": [see below](#this-gt7-is-not-the-copy-that-gt7-ee-knows). When the message
  says that it could not be closed, close it yourself, now.
- "The eboot.bin in a backports folder is not the one that GT7 EE knows": [see below](#an-ebootbin-in-a-backports-folder).
- "A drive took too long to answer": close GT7 if it is still open, wait a moment and start it again.
  [More on it](#an-ebootbin-in-a-backports-folder).
- "GT7 runs without patches": the notification and the web page name the patch and the reason;
  `/data/gt7-ee/startup.log` has the details.
- "The launch hook is not in": GT7 would start unchanged. The page names the reason, and the payload keeps trying by
  itself. It needs kstuff, which every console that runs game dumps has loaded; load it first.
- "Something else handles the start of games": another patch payload is loaded, or was. Restart the console and load only
  this one.
- "Restart the PS5 now. Until then start no game, no app and no payload": do just that. Part of what this payload put into
  the PS5's memory is gone, and the next program you start would switch the PS5 off. A restart puts it right, and nothing is
  lost.
- The page says "settings not known" while GT7 runs: GT7 was started before this payload was loaded, or without it. Close
  GT7 and start it again.
- "Setting up the home-screen icon went wrong. Restart the PS5": do just that, too.
- "GT7 EE is set to PPSA01317, this is PPSA01316" (or the other way round): both copies of GT7 are on this PS5, and it
  works with one of them at a time. Close GT7 and restart the PS5, then it takes the copy you started last. Each copy has
  careers, backups and choices of its own.
- "left out on this firmware": the console loads GT7 at another address, and Race Display, More wheel offsets and Flag do
  not work there. Everything else is in.
- "The PS5 did not lock the memory of GT7, so nothing went in" (firmware 14): without that the PS5 can take a patch out
  again in the middle of a game, which could spoil a save. GT7 runs as without this payload. A report helps.
- "This copy of GT7 is locked by the PS5 on firmware 14": there the PS5 can keep the program of a copy from disc or from
  the PlayStation Store locked, so that nobody can read or change it. A dump of the game works there. Nothing went in and GT7 runs unchanged, so **Offline
  Mode is not on** and your offline career does not load. It is not lost. The file cleaner does not help, nothing is wrong with your files.
- "The online save broke off: its end is missing": GT7 does not import such a save, because a part of your career would be
  gone. The career in it stays as it is, and GT7 starts a new one. If you had chosen the import on the page before, GT7
  closes instead: change that under **At the next start** in Save Data. Look at **Go back to the online save** in Save Data
  first: when it says "Comes back: first copy", GT7 EE has a whole copy of its own. Or add a whole copy of that save from
  this PS5 with **Phone or PC** and import it there.
- "The online save comes from a newer version of GT7": you played online with 1.72 or later. GT7 1.71 cannot take that save
  at its start, so it starts a new career. Go to the world map, close GT7 and import on the page: most of a career of 1.72 or
  1.73 [can be brought over](saves.md#the-career-of-a-newer-gt7). If you had chosen the import on the page before, GT7
  closes once and forgets that choice.
- "GT7 cannot use saves at all (0x809f0001)": your career is not damaged, and a backup does not help. Very likely the file
  `sce_sys/keystone` is missing in this copy of GT7. Some tools leave it out when they convert a package. Take it from the
  original package and pack the game again.
- You want to use another save tool: only after a restart of the PS5 without GT7 EE loaded, so take GT7 EE out of the
  autoload first. On a PS5 where GT7 EE had run, the console switched itself off twice when a save tool was loaded. The
  cause is not known.
- "The files of GT7 are clean already": GT7 was closed because something in it is changed, but its files are not. Take other
  GT7 payloads out of the autoload, restart the PS5 and load only GT7 EE. If GT7 is closed again, please send a
  [report](#report-a-problem).
- Port 7210 in use: another GT7 patch payload is loaded. Take it out of the autoload and restart the console.
- "Failed to get sales list" and an empty used car dealer: that is version 1.0.0 without ShadowMountPlus 1.7
  beta 4 or newer. Take GT7 EE 1.0.1 or newer, it does not need ShadowMountPlus. Nothing in your career is damaged.
- A dealer is empty and you put a list of your own there: GT7 takes every whole list, also one without cars. Delete
  `/data/gt7offline/shop_catalog_1710.json`, then the dealers have the usual cars.
- "The car list you changed cannot reach GT7": you changed `/data/gt7offline/shop_catalog_1710.json`, GT7 reaches
  `/data` only with ShadowMountPlus 1.7 beta 4 or newer, loaded before GT7, and the copy for GT7 could not be made. The
  dealers have the usual cars until then.
- A settings file that cannot be read is kept as `config.invalid.json` or `mods.invalid.json`, and the defaults are used.

## After the update to 1.1.0

For most players nothing changes: settings, careers and backups stay, and the new option is off. These starts are different
from 1.0.1:

- **GT7 is closed a few seconds after its start:** some of its files are not the known ones. 1.0.1 put nothing into such a
  copy either, but let it run. [What to do](#this-gt7-is-not-the-copy-that-gt7-ee-knows).
- **Firmware below 13.00, and GT7's `eboot.bin` is in a `backports` folder:** GT7 starts without patches, so your offline
  career does not load. It is not lost. Put that file [into the game itself](#an-ebootbin-in-a-backports-folder).
- **Firmware 13.00 or newer, and the `eboot.bin` in a `backports` folder is neither the clean one nor an original copy's:**
  GT7 starts without patches or is closed, also when it worked with 1.0.1. Put the clean one there, or take it out.
- **Below 13.00 a USB drive was asleep:** GT7 is closed once. Wait a moment and start it again.
- **`PPSA01316`:** 1.0.1 left it alone, now it gets patches, too. With both copies on one PS5, GT7 EE works with
  `PPSA01317` until you start the other one and then restart the PS5.
- **Firmware 14:** 1.0.1 did nothing there. Now players have it running on 14.00, 14.10, 14.23, 14.40 and 14.42, with a dump
  of the game. Nobody has tried 14.20 and 14.22 yet. The PS5 can lock an original copy there, as seen with
  one from disc: it runs without patches. Copy your saves before the first start.

**Do you want GT7 to start as without GT7 EE?** Take it out of the autoload and restart the PS5. Settings, careers and
backups stay, but the offline career needs GT7 EE. Copy your saves first when another GT7 mod is in the files: then nothing
protects your online career from it.

## This GT7 is not the copy that GT7 EE knows

Some places in the game hold neither the bytes of the clean 01.710.000 nor those of an original copy, from disc or from the
PlayStation Store: 1.0.1 and newer take both. Another GT7 mod, made by someone else, looks like that, and it can empty your online career. So
GT7 is closed a few seconds after its start, which is meant to be before it opens the online save. It
can be one of three things. Go through them in this order:

1. **Another GT7 payload was loaded since the PS5 was started**, for example a local GT7 server. It can change the game in memory at every start. Take it out of the autoload, restart the PS5 and load only GT7 EE.
2. **The game files have another GT7 mod in them,** made by someone else. The [file cleaner](#clean-older-game-files) finds out and makes them clean
   again, on firmware 13.00 to 13.60 right on the PS5. Such a copy works by itself, and without GT7 EE nothing stops it.
3. **Neither: GT7 EE does not know this copy yet**, for example a backport by somebody else. Please send the
   [report](#report-a-problem). It says which places differ and what is there.

To play such a copy all the same, take GT7 EE out of the autoload and restart the PS5. Then GT7 starts as before, and
nothing protects the online career from another GT7 mod in the files: copy your saves first.

## An eboot.bin in a backports folder

ShadowMountPlus and Kraken Mount can lay files from a folder `backports/PPSA01317` over the game. On firmware 10.20 a PS5
switched itself off at every start of GT7 with the clean `eboot.bin` there and patches on top. With the same file in the
game itself it worked. On 13.60 a player has the clean one there without trouble. Why is not known, so GT7 EE leaves GT7 as
it is and says so:

- **Below firmware 13.00** with any `eboot.bin` for GT7 in such a folder, also a clean one.
- **From 13.00 on** only with one that it does not know, so neither the clean one nor an original copy's, for example a
  backport for older firmware. GT7 EE then looks at the places that other GT7 mods change. Is one of them changed, GT7 is closed a few seconds after its start, as
  [above](#this-gt7-is-not-the-copy-that-gt7-ee-knows). Else it runs, without patches.

Below 13.00 GT7 is not looked at then, and not closed. If that `eboot.bin` has another GT7 mod in it, that mod works and
can empty your online career: do not play with it.

What to do:

1. Put the `eboot.bin` into the game itself. A game folder: copy it over the one in there, and keep the old one. An image
   (`.ffpkg`, `.exfat`, `.ffpfsc`) or an installed package cannot be changed: it has to be built again with this `eboot.bin`
   in it, and an installed package installed again. Copy your saves first.
   With firmware 13.00 or newer you can put the clean `eboot.bin` into the `backports` folder instead.
2. Remove the `eboot.bin` from the `backports` folder. The message says on which drive it is. `fakelib` and the other files
   there can stay.
3. Restart the PS5, or start GT7 from the page.

"A drive took too long to answer": a start of GT7 waits 5 seconds for the look into these folders. Below firmware 13.00 GT7
is closed after that, because nobody can tell what is on that drive. From 13.00 on GT7 EE looks at the places that other
GT7 mods change: is one of them changed, GT7 is closed there, too, else it runs without patches. A USB drive that was
asleep is the usual reason. Close GT7, wait a moment and start it again. Does it come each time, unplug the drive.

## Report a problem

**Report a problem** on the Help page makes a text to paste into an
[issue](https://github.com/lowbit/gt7-enhanced-edition/issues). Open the page on a phone or PC to copy it or save it as a
file. You see all of it first, and nothing is sent.

- In it: version, firmware, title ID, how the launch hook was found, where the PS5 loaded GT7, if a `backports` folder has
  an `eboot.bin` for GT7, what the check of your GT7 found, how the last start ended, which options are on, and the last
  log lines the payload knows to be harmless, also from the time before. If the car dealers have the usual list or one you
  changed, how GT7 gets it, and how large its file is. If GT7Patcher or gt7-server is loaded, and how many other payloads
  are: never their names.
- Not in it: names, user or account ids, addresses of your network, anything from your saves.
- For a copy of GT7 that is refused, choose its `eboot.bin` in the file cleaner first: the report then says which parts of
  the program differ from the clean game, or that it is an original copy. It holds checksums and, for at most 40 places that
  differ, the first 8 bytes that are there. No game files.

**No page?** Send `/data/gt7-ee/startup.log` and `startup-before.log`, and your firmware, jailbreak and kstuff with their
versions. When not even the message "starting on port 7210" comes, there is no log: then only the versions, and
the name of the loader you use. "Does not know firmware 14.60" (or another number) means that this version was not made for
your firmware: it ended at once and changed nothing.

**No icon on firmware 14?** There the payload does not put it in by itself, because nobody has tried it yet. Open
`http://<PS5 address>:7210` on a phone or PC. **Help**, **Put the icon back** puts it on the home screen. The address is on
the PS5 under Settings, Network, Connection Status, View Connection Status: "IPv4 address".

## Clean older game files

GT7 EE closes a copy of GT7 that has another mod in its files, made by someone else. The file cleaner makes the clean files out of your own
ones. It recognises them by their SHA-256; when it does not know one, it changes nothing. An original copy, from disc or
from the PlayStation Store, has nothing to clean and works as it is.

**On the PS5**, with firmware 13.00 to 13.60, `PPSA01317` and
[ShadowMountPlus](https://github.com/drakmor/ShadowMountPlus) 1.7 (beta 2 or newer) loaded. It works for an installed
package, an image and a folder:

1. With GT7 closed, open this page, choose **Start GT7**, then **Clean the files**.
2. GT7 opens and is closed again by itself after a few seconds: its files can only be read while it is open. It is
   meant to be closed before it gets as far as your online save. Leave the controller alone.
3. Start GT7 again when the page says so, after about a minute.

- The game itself is never changed. The clean files go into `/data/homebrew/backports/PPSA01317`, and ShadowMountPlus lays
  them over the game at every start. Keep ShadowMountPlus loaded.
- Files that were in that folder stay; one with the same name is kept in `/data/gt7-ee/cleaner`. **Take the clean files
  out** in the file cleaner puts everything back as before. Do that before you install another version of GT7.
- About 380 MB of free space are needed for the work, 160 MB after it. After a power cut in the middle, load GT7 EE again:
  it puts everything back.
- It waits until there is a copy of your online save.
- "Reading the game files took too long": GT7 is not kept open for it, and nothing was changed. Use a PC.
- **Below firmware 13.00** it refuses: GT7 must not have its `eboot.bin` in a `backports` folder there,
  [see above](#an-ebootbin-in-a-backports-folder). Use a PC.
- **On firmware 14** it refuses for now: nobody has seen GT7 start there with such a folder. Use a PC and put the files into
  the game itself.
- **With `PPSA01316`** it refuses, too: nobody has shown yet that these clean files are right for it.

**On a PC**: open the file cleaner there and add the files it lists. You get a ZIP of about 160 MB. Close GT7 and unpack the
ZIP over the game folder; keep a backup of the old files. For an installed package or an image, build it again with these
files. Only from firmware 13.00 on they may also go into ShadowMountPlus' `backports/PPSA01317` folder; that works for one player
on 14.10, too. Nothing is uploaded.

**Copying the files off the PS5 with ftpsrv?** It hands out program files decrypted, and the cleaner knows none of those. Get
them as they are: the command `SELF` switches it for one connection, for example `curl -Q SELF ftp://<PS5>:2121/<file> -o eboot.bin`.

It knows three kinds of such a copy; on a PC their files became exactly the clean ones. The way on the PS5 is new: it was
tested on firmware 13.00 with a clean copy that was treated as a changed one. It does not know every changed copy yet. Then it
says "not known yet" and changes nothing. Please send a [report](#report-a-problem) then, so that the copy can be added.
