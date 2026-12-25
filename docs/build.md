# Build it yourself

With [Docker](https://www.docker.com/), in a clone of this repository, on an x86-64 PC. This is also what GitHub Actions
does for a release, and it gives the same file:

```sh
docker build -t gt7-ee-build tools/docker
docker run --rm -v "$PWD:/src" gt7-ee-build make release     # build/gt7-ee.elf
```

The tests write a lot: on Windows, put the clone into WSL, on a Windows drive they take many times longer.

Without Docker, on Linux or WSL: **clang 22** (releases use 22.1.8 from [apt.llvm.org](https://apt.llvm.org/)) with lld and
llvm, and the **[PS5 payload SDK](https://github.com/ps5-payload-dev/sdk) v0.42** at `/opt/ps5-payload-sdk`, or where
`PS5_PAYLOAD_SDK` says, but with a newer start code (`target/lib/crt1.o`): that of v0.42 ends before `main` on firmware
14.00 and newer. gcc, binutils, make and python3 are needed, too. [tools/docker/Dockerfile](../tools/docker/Dockerfile) has
the exact steps.

```sh
make release     # build/gt7-ee.elf
make             # the same file with routes to inspect the running game, for development
make test        # tests that need no game files
make test-cleaner                                      # the file cleaner, needs node
make test-page                                         # the web page in a browser, see tests/test_page.js
make test-sites ELF=eboot.elf                          # every patch against the clean game
make test-career MEMORY=memory.dat OFFLINE=gt7save.bin # the career move, with decrypted saves
```

- Every build checks the finished payload and runs its start code up to `main` on this machine (`tools/check_kernel_calls.py`,
  `tests/run_start.c`), as on every firmware the SDK knows and on every number it does not. That needs gcc, binutils and
  an x86-64 CPU with AVX2. The build stops with another start code than the Dockerfile's when `src/start.c` and the SDK do
  not know the same firmware.
- A new firmware needs: the SDK commit that knows it (Dockerfile), its number in `src/start.c`, its kernel in
  `tests/run_start.c`, and the places of its ShellCore for the icon in `src/engine.c`.
- The web page is in `web/`. `python3 generate.py --page && python3 generate.py --race-menu && node tools/mock_api.js`
  shows it with made-up data at `http://localhost:7210/`, no PS5 needed. `/keys` on the payload is a page to test the keys of a controller.
- `python3 tools/maps.py <folder>` rebuilds the maps from Natural Earth's land polygons.
- `python3 tools/balance.py` rebuilds Balance from `data/world_circuits.json`.
- `python3 tools/dealers.py` puts the prices of `data/dealers.json` into the offline patch. With `--renew` and a clone of
  ddm999/gt7info it takes newer ones from there first.
- `python3 tools/clean_sites.py eboot.elf` renews the checksums in `data/clean_sites.json` after a patch changed. `eboot.elf`
  is the clean game's `eboot.bin`, unpacked to a plain ELF.
- `python3 tools/clean_blocks.py eboot.elf` makes `data/clean_blocks.json`, the checksums a report compares `eboot.bin` with.
- `python3 tools/read_report.py report.txt` says what a report means.
- `python3 build_cleaner.py --reference <clean game folder> --old <patched game folder>` rebuilds `data/cleaner.json`.

## Releases

A tag (`v1.0.0`, the same as `VERSION` in `src/main.c`) makes GitHub Actions build the payload, run the tests and make a
draft release with four files: `gt7-ee.elf`, its SHA-256, and `payloads.json` and `icons.json`, which make the release a
source for Payload Manager ([tools/payload_manager.py](../tools/payload_manager.py)). The draft is published when that
SHA-256 is the one of the file that was tested on a PS5.

Payload Manager reads the files of the **latest** release, so everybody with the source is offered what is published as
such. Publish a test version as a pre-release.
