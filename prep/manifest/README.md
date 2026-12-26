# The list of the disc's files

`rmge01.json` holds the path, size and SHA-1 of every file on the USA disc, and nothing from the files themselves. The prep tool checks a
player's dump against it. It isn't here yet: only someone with the disc can make it, once.

## Making it (owner)

1. In `prep/`, with your own dump. RVZ needs no key:

   ```
   cargo run --locked --release -p gxprep -- manifest <your dump> manifest/rmge01.json
   ```

   It takes the disc image, not an extracted folder, because only the image carries the disc's own hashes, and every byte the list is
   made from is checked against them. It also checks the disc ID and `main.dol`. If anything is wrong it says what, and writes nothing.

2. Read what it prints. With a full `.iso` (and `--key <your key file>`) it also says whether the whole-image SHA-1 in
   [prep-tool.md](../../docs/prep-tool.md) matches. If it does, that value is no longer unconfirmed: say so in your report.

3. In `embed.rs`, change `None` to `Some(include_str!("rmge01.json"))`.

4. `cargo test --locked`. It fails if step 3 was forgotten or the list doesn't fit the tool.

5. Commit both files. A second dump, or the same one in another format, must give the same file, byte for byte.

## Format

Written by `gxprep manifest`, read by `prep/core/src/disc/manifest.rs`; don't edit it by hand. Files are sorted by path without regard to
capitals. There are no dates, no names of computers and nothing about the dump it was made from.

```
{
  "format": 1,
  "disc_id": "RMGE01",
  "revision": 0,
  "main_dol": {"size": 0, "sha1": "..."},
  "files": [
    {"path": "Folder/File.arc", "size": 0, "sha1": "..."}
  ]
}
```
