# When something goes wrong

- "GT7 was closed because its patches went in only in part": start it again.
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
- Port 7210 in use: GT7Patcher is loaded. Take it out of the autoload and restart the console.
- A settings file that cannot be read is kept as `config.invalid.json` or `mods.invalid.json`, and the defaults are used.

## Report a problem

**Report a problem** on the Help page makes a text to paste into an
[issue](https://github.com/lowbit/gt7-enhanced-edition/issues). Open the page on a phone or PC to copy it or save it as a
file. You see all of it first, and nothing is sent.

- In it: version, firmware, what the check of your GT7 found, how the last start ended, which options are on, and the
  last log lines the payload knows to be harmless.
- Not in it: names, user or account ids, addresses of your network, anything from your saves.
- For a copy of GT7 that is refused, choose its `eboot.bin` in the file cleaner first: the report then says which parts of
  the program differ from the clean game. It holds checksums, no game files.

## Clean older game files

If the game files were patched for offline play before, open the file cleaner on the web page, best on a PC, and add the
files it lists. It recognises them by their SHA-256, restores the original bytes in your browser and gives you a ZIP of
about 160 MB. Close GT7 and unpack the ZIP over the game folder; keep a backup of the old files. Nothing is uploaded, and
files it does not know are refused. So far it was tested with made-up files only, not yet with a real patched copy.

One patched copy is known and still refused, and the page says so: in its `right.sprx` nearly every byte differs, so the
cleaner would have to carry the game's own file.
