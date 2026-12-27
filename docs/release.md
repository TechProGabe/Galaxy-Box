# Releases

`tools/package.py` makes everything a release has, and looks through it. The workflow only runs that script on GitHub's computer and puts the
result into a **draft**. Nobody else sees a draft. Publishing it is one click, and the owner's.

There is no release yet.

## What is in it

| file | what |
|---|---|
| `Galaxy-Box-Prep-<version>.html` | for players, and all they need: the prep page with Galaxy-Box itself inside |
| `Galaxy-Box-<version>.zip` | the same page, a text with the steps, and the program as files, for updates and for looking at |
| `Galaxy-Box-Site-<version>.zip` | the same page as a website; `pages.yml` puts it on GitHub Pages |
| `Galaxy-Box-<version>.map` | for us: `tools/sym.py` needs it to read a player's crash report |
| `SHA256SUMS.txt` | the hashes of all four |

The zip:

| file | from |
|---|---|
| `README.txt` | `tools/player_readme.txt`: what players need, making the pack, copying, updating, going back |
| `Galaxy-Box Prep.html` | `prep/web/build.py --own`, with all the other files of the zip inside. Works from the disk, without internet |
| `Galaxy-Box/default.xbe` | `tools/build.py`, built to start the game |
| `Galaxy-Box/LOADING.GXM` | our private release `music-1`, by its hash in `tools/pins.json` |
| `Galaxy-Box/default.tbn` | `assets/title_image.png` under the name that XBMC4Gamers and its relatives look for |
| `LICENSE.txt`, `NOTICE.txt` | ours |
| `LICENSES.txt` | the license texts of everything made by others, put together by `tools/notices.py` |

**There is no ISO in it and no make-xiso.** An ISO of the program alone has no use, and one with the game can only be made by the player. The prep page
makes it, from the player's dump and the files that the page carries.

## Making one on your own computer

First once: `python3 tools/setup.py`, and Rust 1.96.0 with the target `wasm32-unknown-unknown`. Then, with everything committed:

| Mac, Linux | Windows |
|---|---|
| `python3 tools/package.py` | `py tools\package.py` |

The files are in `dist`. If something isn't as it has to be, the script says what, and writes nothing.

- It stops if anything is changed or new in the checkout, and it leaves out `GXB_` settings and compiler flags from your terminal. So it can't
  become a developer build by accident. It sets `GXB_START_GAME=1`: without that a build stops before the game.
- It brings Petari and our patches to the committed state, and stops if you have work there that isn't exported.
- All checks of `tools/checks/run.py` run, and in the strict way, where a check that can't run is a failure.

**The same commit gives the same bytes**, in any folder. The zip has a fixed date and isn't compressed, because what compression gives
depends on the version of zlib. Every build's XBE gets its header from
`tools/xbe_header.py`, with the commit's time and without the folder it was built in ([toolchain.md](toolchain.md#the-xbes-header)). The package holds
`build-xbox/default.xbe` as it is. Not proven yet: that Linux, Mac and Windows give the same
XBE (card F06). Until then, a release comes only from the workflow.

The map is the exception: ThinLTO puts a number made from the folder's path behind some names in it. Nothing else differs.

The folder of the checkout can't have a space in its path: the game's compiler options split there (`cmake/petari.cmake`).

## What is looked at

In the finished zip, not in the files it was made from. `python3 tools/package.py --check <zip>` does only this part, for the commit that is
checked out and built.

- Exactly the files above, in that order, and nothing in the zip that the script doesn't write.
- No game data, by the first bytes of each file, and no keys: the same rules as for the repo.
- No home folder, no path of this checkout, no name or address from git's settings and no login name. In the page's encoded program too, and in the map.
- The XBE is of this version and commit without changes, is a release build, starts the game, and has no developer parts.
- The page carries the same files as the zip, and isn't the page for tests. The same for the website.
- `LOADING.GXM` is the pinned song.
- `LICENSES.txt` has an entry and a text for every part.

### Licenses

Nobody keeps a list by hand. The parts come from where they can't be forgotten:

| part | found by |
|---|---|
| crates in the page | `cargo metadata` for the locked versions: everything that is compiled in, not what only builds or tests |
| Rust's standard library | the file that Rust brings along for it |
| libraries in the XBE | the linker's map: every library that something in the program is from |
| projects we include or adapt | the list in `NOTICE` |

**A part without a text stops the package**, and the message says what to do. Texts that nothing brings along are in `tools/licenses`, each for one
version: a new version needs a new look.

## Before the first release

The owner decides or does these:

1. **The source has to be open.** The program is under the GPL, and so is RXDK, which is linked into it. Whoever gets the program has to be able to get the
   source of that version. `README.txt` links to it, and the link works only once the repository is public. The mirror release `toolchain-1` and
   Petari's commit belong to it.
2. **Start it once on the console.** The picture in the XBE's header is ours now, and there is no signature. That is decided and in every build, but until a
   build with this header has started on a real Xbox it is only tested on the made-up console.
3. Is everything in [sources.md](sources.md) that needs a permission allowed, or not used?

## Making a release, step by step

The lead:

1. All cards for this version are merged, and CI is green on `main`.
2. Set the version in `CMakeLists.txt` and in `prep/Cargo.toml`, run `cargo check` in `prep` so that `Cargo.lock` follows, and commit. If the pack's
   version changed since the last release, the notes have to say that players make the pack again.
3. Run `tools/package.py` once on your own computer. It finds nearly everything that the workflow would stumble over.
4. Ask the owner. With a yes, tag the commit on `main`: first `v0.2.0-rc1`, for the test. The number has to be the one in `CMakeLists.txt`.
   `git tag v0.2.0-rc1`, then `git push origin v0.2.0-rc1`.
5. The workflow makes the draft. If it fails there is no draft: repair it, and use the next number. Never move a tag.

The owner:

6. Under **Releases** on GitHub, open the draft and download `Galaxy-Box-Prep-<version>.html`. Do what it says, as a player would. Start
   the game, save, load, and update from the version before.
7. If all is well, the lead tags the same commit as `v0.2.0`, and there is a second draft. Its `default.xbe` is the one that you tested, byte
   for byte: only `README.txt`, and with it the page that carries it, has another version in it. The hash of `default.xbe` shows it.
8. Write into the notes what is new, what doesn't work yet, and whether the pack has to be made again. Click **Publish release**. Delete the draft of the test.

If a release turns out bad: mark it as a pre-release and say in its notes what is wrong. Don't replace its files. Make a new version.

## The website

`https://techprogabe.github.io/galaxy-box/` will be the prep page for players who don't want to download it. It isn't on yet: with it everybody can get
Galaxy-Box, so it starts with the first release and not before.

- **The same page.** `prep/web/build.py --site` leaves Galaxy-Box itself out of the page and puts it beside it. So opening the page costs 0.7 MB.
  The rest, 13 MB, is loaded once a player's disc has passed the check, and compared with the hashes in the page. The disc never leaves the player's computer:
  the page's policy allows only its own address, and GitHub's server takes no files.
- **Traffic.** GitHub asks for less than 100 GB a month: about 7,000 players who make their files, or 140,000 who only look. The page to download lies
  under Releases, where that limit isn't.
- **What goes there** is a file of the release, made and looked through by `tools/package.py`. `pages.yml` builds nothing. It does nothing for a draft,
  for a test release (`-rc1`) or while the repository is private.

Try it on your own computer, with a folder that holds `default.xbe` and what else belongs to it:

    python3 prep/web/build.py --own <folder> --site build-prep/site
    python3 -m http.server --bind 127.0.0.1 --directory build-prep/site 8000

and open `http://127.0.0.1:8000`. Turning it on, once, by the owner, when the repository is public and before the first release is published:

1. On GitHub: **Settings**, **Pages**, and under **Source** choose **GitHub Actions**.
2. **Settings**, **Environments**, **github-pages**: under **Deployment branches and tags** add the tag rule `v*`. Without it GitHub refuses, because a
   release belongs to a tag.

To go back to an older version: **Actions**, **Website**, **Run workflow**, with its tag.

## The workflow

[`release.yml`](release.yml) lies here until the lead puts it into `.github/workflows`. It runs for tags that begin with `v`, and only for commits on `main`.
The job that builds may only read. The job that makes the draft may write, and runs nothing from the repository. Actions are pinned to commits, and tools come
only from our own mirror. It uses no caches, so it takes longer than CI.

## Badges for the README

They work once the repository is public and has a release. Then add them to the row under the logo:

```html
<a href="https://github.com/TechProGabe/galaxy-box/actions/workflows/ci.yml"><img src="https://github.com/TechProGabe/galaxy-box/actions/workflows/ci.yml/badge.svg" alt="build"></a>
<a href="https://github.com/TechProGabe/galaxy-box/releases/latest"><img src="https://img.shields.io/github/v/release/TechProGabe/galaxy-box?label=release&color=52b043" alt="latest release"></a>
<a href="https://github.com/TechProGabe/galaxy-box/releases"><img src="https://img.shields.io/github/downloads/TechProGabe/galaxy-box/total?color=ffb95e" alt="downloads"></a>
```
