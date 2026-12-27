# Made-up game packs

Makes a disc and a pack out of nothing, so that console and host code can be tested without game data. File names are
those the code looks up. What is in the files is invented: boxes for models, squares for pictures, dots for letters.

```
cd prep
cargo run -p gxfixture -- <out folder>                  # tiny
cargo run -p gxfixture -- --size stage <out folder>
```

This writes `GALAXY.GXP` and `manifest.txt`, which has a line for every file in the pack: scene, type, size, the
converter that made it, path, and what it is. `--disc` also writes `disc.rvz`, the disc that the pack was made from.

| Size | What for |
|---|---|
| `tiny` | One of everything the converters know. About 300 KB. |
| `stage` | What the game loads for the strap screen, its stationed files, the title screen and file select, two galaxies with one planet each: `EggStarGalaxy`, and `HeavensDoorGalaxy` with a crowd of enemies and things, and an observatory with everything that stands there. About 5 MB. No sound files: the game starts silent. |
| `dome` | `stage` with one of the observatory's domes and the galaxies in it, for a player who has the first grand star (`DOME` in `src/lib.rs`). In `stage` nobody can have it, and there the game asks two questions when a galaxy is left. |
| `loud` | `stage` with the sound files of `tiny`, for the start with sound. |

The files are written as the Wii has them, put on a disc image (RVZ without compression, which needs no key), and then
go through the disc reader, the converters and the pack writer that a player's disc goes through. One check is left
out: the hash of `main.dol`, which a made-up program can't have. So whatever checks for the real program refuses `disc.rvz`.

## The lists

`lists/tiny.txt`, `lists/stage.txt`, `lists/planet.txt`, `lists/scenes.txt`, `lists/observatory.txt` and `lists/dome.txt` say what is on the disc, `lists/sound.txt` the sound files of `tiny` and `loud`. Indented lines belong to the line above them.

- `archives <folder> <name>... [also=<folder>,...]`: one archive for each name, all with the contents below, and the same in the folders after `also=`. `$` stands for the name.
- `disc`: files that aren't in an archive. `program`: the three files inside `main.dol`.
- `scene <number>`: the scene of everything after it.
- `let <name> <words>`: `@<name>` stands for these words from here on.
- `a{b,c}` is `ab ac`. In a row of a table it makes two rows.

| In an archive | Makes |
|---|---|
| `model <name>... [joints=a,b:a] [materials=] [texture=<format>\|none] [kind=bdl4\|bdl3\|bmd3\|bmd2\|bmt3] [size=] [skinned] [inside] [bends=<name>]` | A box for each material. `bends`: an indirect stage moves their textures by a picture that is the same wherever the name is. `b:a` hangs `b` on `a`. `inside`: seen from within, for a sky. |
| `bck`, `bca`, `btk`, `brk`, `bpk`, `bpa`, `btp`, `bva`, `blk`, `bla`, `bxk`, `bxa` `<name>... [frames=] [for=]` | Animations of the model above, or of the joints or materials after `for=`. |
| `sounds <name>` | `.bas` |
| `texture <name>... [format=<format>,...\|all] [width=] [height=] [levels=] [tpl] [shaded]` | `.bti`, or one `.tpl` with all formats. `shaded`: too many colors to be compressed |
| `layout <name> [middle] [panes=] [bounds=] [buttons=outside:inside] [pictures=] [windows=] [texts=] [groups=name:a+b] [font=]` | A layout. `a/b` puts `b` into `a`, `a:x` gives `a` the user data `x`. With `middle` nothing is laid out in rows |
| `move <name>... [panes=] [frames=] [everything]` | Animations of the layout above |
| `font <name>... [ways] [letters=few]` | A font; `ways` uses all ways to map characters |
| `font <name>... controls` | A font of colored pictures, the size of those of the game's controls |
| `table <name> <column>:<type>...`, then rows `\| cell cell` | A table. Types are in `src/wii/table.rs`. `-` is empty, `..` repeats the last cell to the end, `sjis:8367` are the bytes of a name that isn't ASCII. |
| `camera`, `path` | Same as `table` |
| `shot <name> [keys] [frames=]` | `.canm` |
| `ghost <name>... [frames=]` | `.gst`: a recorded race |
| `settings <file name>...` | Settings as text, for `.fur.txt` and `.nrm.txt` |
| `leftover <file name>...` | A file that the converters leave out of the archive |
| `collision <name>... [size=] [height=]` | `.kcl`: a square floor |
| `messages [flow]`, then rows `> <id> <text>` | `Message.bmg` and `MessageId.tbl`. No text: the text is the ID. `{1.1:}` is tag 1 of group 1, with its bytes after the `:`. `talks=A/B,C?,D`: conversations. `/` is the next page, `,` the next conversation, `?` asks something |
| `effects <name>... [blocks]` | `Particles.jpc` and `ParticleNames.bcsv`. One with `Loop` in its name never ends by itself |
| `movie <name>... [sound] [frames=] [room=]` | `.thp`. `room=` KB in all, filled with zeros, for a test that puts a movie of its own there (`tests/console/movie.cpp`) |
| `soundarchive <folder> stream=<path>` | `SMR.szs` with two banks, four sounds and five waves of all formats, and `Waves/Made1_0.aw`, `Waves/Made2_0.aw` |
| `stream <name>...` | `.ast`, two channels, a loop that starts and ends inside blocks |
| `sequence <name>... [loop] [packed]` | `.bms`: four notes on one track, drums on another. `packed`: in Yaz0 and called `.szs`, as in the disc's `JaiSeq.arc` |
| `phrases`, `speaker` `<name>...` | `.bme` and `.bmt`, `.bct` and `.csw` |
| `chords`, `remixes` `<name>...` | `.cit`, `.brs` |
| `folder <path>`, `archive <path>...` | An empty folder, an archive inside |

Archives take `packing=yaz0|yay0|none`. An animation with `Wait` or `Loop` in its name starts over at its end, but for those with `Start` at the end of it; all
others play once, because the game waits for them.

## A new converter

`cargo test -p gxfixture` fails when a converter or a pack type has no file in `tiny`. Then:

1. Write the source format in `src/wii/`, from the layout the converter reads. Whole numbers and simple float math only:
   the bytes must be the same on every system.
2. Add a word for it to `Folder::item` in `src/list.rs`.
3. Use it in `lists/tiny.txt`, and take the type off `WAITING` in `tests/packs.rs`.
4. Put the new hashes into `GOLDEN` there. They also change when a converter's results change on purpose.

## What `stage` doesn't have

- Files no converter takes yet: `HomeButton2/SpeakerSe.arc`, `home.csv` and `config.txt`, the two files in
  `ModuleData/`, `MiiFaceDatabase.arc` (`RFL_Res.dat`).
- Sound. `tiny` has some of every kind, not under the names the game asks for, but for `SMR.szs`.
- `HomeButton.arc` is only a layout with that name. It is on the disc and left out of the pack, as on a real one
  (`prep/core/src/conv/skip.rs`). The home menu's own files aren't on it.
- Scenes after file select, and Mario's movements as anything but a turning box.

The names come from reading Petari's source, and from running it: `tests/dvd/test_start.cpp` takes the game from its entry point
through the title screen to the file select with this pack. What comes after that may still lack names.
