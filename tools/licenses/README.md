License texts that a release needs and that nothing else brings along, unchanged. `tools/notices.py` puts them into the package.

| file | from |
|---|---|
| `picolibc-1.8.11.txt` | `COPYING.picolibc` of [Team-Resurgent/picolibc](https://github.com/Team-Resurgent/picolibc) at `76a63c34`, which RXDK-Libs `1c4b97e1` builds. The number has to be the one in the SDK's `picolibc.h` |
| `ruzstd-0.8.2.txt` | `LICENSE` of [KillingSpark/zstd-rs](https://github.com/KillingSpark/zstd-rs) at `fcc40ba1`, the commit that the crate names. The crate itself has no license file |
| `opencrossing.txt` | `LICENSE` of [TechProGabe/OpenCrossing-Xbox](https://github.com/TechProGabe/OpenCrossing-Xbox) at `f56d9c12` |

Another version of a crate without a license file, or of picolibc, stops the package until its text is here.
