# Save Data: your careers, import, backups and the way back

Offline Mode has a save of its own, so it starts with a new career. But the online game keeps a full copy of your career
on the console, in each user's `sce_sdmemory` save, and that copy can be brought into the offline game: garage, credits
and progress carry over. The online save has to be from this console; saves of another one cannot be opened.

GT7 comes as `PPSA01317` and as `PPSA01316`, and the PS5 keeps the saves of the two apart. So does the payload: what it does
with one copy never touches the other, and an import takes the online save of the same copy.

## No offline career yet: GT7 asks

When you start GT7 without an offline save and the online save holds a career, GT7 asks: **Import** or **New career**.

- **Import** loads the online career into the running game. GT7 saves it in the first minute. If you close GT7
  before that, it asks again.
- **New career** is remembered for that user and not asked again. You can still import later on the page.
- An online save that is not complete is not imported, and GT7 says so.
- An online save that a newer GT7 wrote (1.72 or later) is not offered: GT7 1.71 cannot read it and would crash. GT7 starts
  a new career, and a notification says why. After that, most of the old one can be imported on the page,
  [see below](#the-career-of-a-newer-gt7). If you had chosen the import on the page before, GT7 closes once, and the next
  start begins a new career.
- An online save that broke off, so that its end is missing, is not offered: GT7 starts a new career, and a notification says
  why. The career in that save stays as it is, and playing offline does not make it whole. Look at **Go back to the online
  save** first: when it says "Comes back: first copy", GT7 EE has a whole copy of its own. Or add a whole copy of the save
  from this console with **Phone or PC** and import it on the page.
- Not every break can be seen. A save that lost only its last few bytes, or that ends where a part ends, can look whole. A
  save that broke off in the styles is not offered at first, but offline play then writes new styles over that place, and
  after that the save looks whole: small parts behind the styles are gone, the wheels among them, and the cars, credits
  and progress are there. When one of the seven parts that every career needs is gone, the save is never imported.

You can also decide before the start: **Save Data**, **At the next start** on the page has *Ask me*, *Import my online
career* and *New career*.

With both answers the online career stays in the online save as it is. Offline play only changes two records there, driver
and styles (paint, wheels and aero of the cars), and uses the same liveries. The offline save has styles of its own, and only
those are used once there is one. When these cannot be read at a start, or a newer GT7 wrote them in a form that 1.71 does not
know, GT7 goes on without them, and nothing is written over them until the next start. The payload still copies the save once for every user before anything else. Wait
for "GT7 EE is ready" before you start GT7. The copy is kept in `/data/gt7-ee/career/online-original/`.

Use another save tool only after a restart of the PS5 without GT7 EE loaded (take it out of the autoload first): on a PS5
where GT7 EE had run, the console switched itself off twice when a save tool was loaded. The cause is not known.

## You already play offline: import on the page

Close GT7, open **Save Data**, choose **Import online career** and hold the button. This **replaces the offline career** of
that user, which is backed up first. **Undo the import** brings it back, without what you played since the import.

- The new save is built in a copy, read back and checked, and only then takes the place of the old one in one step. If the
  payload or the console stops halfway, the old save is still there.
- An online save that is not complete or that broke off is refused, with the reason. So is one that is newer than the
  offline career: after the import of an older save start GT7 once and play until the world map opens.
- When cars were sold or bought offline, the styles in the online save no longer fit the cars in there. A car with the style
  of another one gets back the one it had in the first copy of the online save, or a plain one: then choose paint and wheels
  again.
- Paint and wheels that 1.1.2 or an older version has mixed up in the offline save stay as they are: restore a backup from
  before that, or choose them again.
- Before you hold the button, the page says whose career is replaced, by which save, and how many cars there are now and
  will be then.
- With **Phone or PC** you can add an online save you copied off this console earlier (`sdimg_sce_sdmemory`). It belongs to
  the player chosen in Save Data and is in `/data/gt7-ee/career/online-saves/<user>/`. A file you put into `online-saves/`
  yourself has no player: everybody can take it, but only by choosing it under **Take it from**.
- Left out, because only the online game uses them: changes waiting for the server (`BATCHQUE`) and broadcast data
  (`BROADCAS`). Liveries and the driver file have saves of their own, which Offline Mode uses as they are.

## The career of a newer GT7

GT7 1.72 and 1.73 write saves that 1.71 cannot read. The import on the page converts such a career. It needs an offline career
to put it into: start a new one, go to the world map, close GT7, then choose **Import online career**. A copy added with
**Phone or PC** works the same way.

| | |
|---|---|
| Comes over | Cars that 1.71 has, with parts, tuning sheets, paint and wheels. Credits, menu books, event results, licences, missions, tickets, gifts, parts in store, statistics, settings |
| Comes over changed | A collector level above 70 becomes 70, the highest of 1.71. The points stay |
| Stays out | Cars that 1.71 does not have, on wish lists and in gifts, too, menu books that it does not have, and what only the newer GT7 notes |
| Not known | A part that only the newer GT7 has: nothing tells it apart, so it may be missing or wrong on a car. Gifts, tickets and events that came with 1.72 or 1.73 |

- The page says before the import how many cars come over and what stays out. When a part of the save is of a kind that
  GT7 EE does not know, from a GT7 newer than 1.73 for example, nothing is imported.
- The layout is known from a save of 1.73. No real save of 1.72 has been tried yet: it should work, because 1.73 only added to it.
- The online save is not changed. The offline career is backed up first, and **Undo the import** brings it back.
- This is new. Look at your cars after the import. If something is wrong, undo it and send a
  [report](help.md#report-a-problem).
- Liveries and the driver file are saves of their own. When a newer GT7 wrote those in a form that 1.71 does not know, GT7
  goes on without them, and they stay as they are.

## Backups

Each time you close GT7, the offline save is backed up if it changed. The last 10 are kept. Backups made by hand, before an
import, a restore and going back to the online save stay until you delete them, and so does the last backup of a career
that a new one replaced. They are in `/data/gt7-ee/career/backups/`, about 64 MB each, and can be restored, downloaded or
deleted on the page. A damaged save is backed up once, and the last 3 of those are kept.

**Restoring when there is no offline save** takes one start of GT7, because only GT7 can make a save that the PS5 knows:
choose the backup, start GT7 as that player, press OK when it says that there is room for the backup. GT7 closes, and the
backup is put in its place by itself. If GT7 starts a new career instead, close it after a minute; the page then goes on
from there. When there is a career with a car in that new save, nothing is replaced until you say so on the page, and
when GT7 plays on with it, the backup does not wait any more.

## Back to the online save

Close GT7, open **Save Data**, choose **Go back to the online save** and hold the button. The console is then as it was
before you played offline:

- The offline career becomes a backup that stays until you delete it, and is gone from GT7. Restore that backup to have
  it again (one start of GT7, see above).
- The online save comes back from the copy that GT7 EE made at its first start. When the online save still is the
  original, it is not touched. When both hold a career and not the same one, you choose; what was in the online save goes
  into the backup too, and so does the PS5's own copy of it when that holds something else. They can be downloaded from
  there, and **Put its online save back** in that backup takes the choice back.
- This needs a whole online career: in the online save, or in that copy. The copy is the online save as GT7 EE found it at
  its first start; when that held no career, there is nothing to go back to.
- There has to be an online save on the console, also a broken one. When there is none, start GT7 once and close it: only
  GT7 can make one.
- Liveries and the driver file are saves of their own and stay as they are. Nothing changes on the servers of GT7.

GT7 EE is still loaded after that, so the next start of GT7 asks for a career again. To stop using it, take `gt7-ee.elf`
out of the autoload of your payload loader and choose **Stop it and remove the icon**.

Only the file of the offline save is deleted. The PS5 clears its own list of saves at the next start of GT7, and may say
then that a save was removed. That is this one.

## When the offline save cannot be loaded

GT7 shows a message and is closed. Nothing is saved over the old save. The page says what is wrong:

- **Could not be read right now:** the console did not let the payload open the save. This does not mean that it is
  damaged. It is tried again by itself. When that goes on for minutes, or GT7 cannot open the save either, the page offers
  the last good backup.
- **Damaged:** the save itself is broken. The page offers the last good backup.
- **Gone:** the PS5 deletes a save that it cannot open, before GT7 gets to see it. GT7 then says that the offline save is
  gone, and starts no new career by itself: **Close GT7** and restore the last good backup on the page, or **Go on**
  without it. If you deleted the save yourself, choose **Go on without it** on the page.
- **No backup can help:** the page cannot repair the save. Delete only the save `gt7offline` of that user with a save
  manager, after a restart of the PS5 without GT7 EE loaded. GT7 then starts without an offline career, and the online one
  can be imported. **Do not delete the data of GT7 in the PS5 settings: your online career may go with it.**
- **GT7 refused one part of it,** for example the cars: restore an older backup that works. When there is none, **Start
  anyway once** lets the next start go on without that part. The part then begins empty and is saved that way at the world
  map. The save is backed up first, and that backup stays.

`career_check` set to 0 in `/data/gt7-ee/config.json` turns off the question and this protection. What happened at each
start is in `/data/gt7-ee/career-start.log`.
