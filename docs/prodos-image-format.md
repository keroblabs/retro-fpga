# Create an empty ProDOS image

From the repository root, run:

```bash
python3 scripts/format-prodos.py multiscribe.po --blocks 1024 --name MULTISCRIBE
```

This creates an **empty**, raw block-order ProDOS image of exactly 524,288
bytes (512 KiB). The volume is named `/MULTISCRIBE`. An existing output file
will never be overwritten.

Supply the desired number of 512-byte blocks with `--blocks` (16–65,535).
The formatter uses the conventional four-block root directory, with 51
available root file entries, and a bitmap starting at block 6. Each bitmap
block describes up to 4,096 volume blocks. The boot and filesystem metadata
blocks are allocated, and every remaining in-volume block is free.

| Volume | Blocks | Free blocks on fresh image |
| --- | ---: | ---: |
| 140 KiB | 280 | 273 |
| 512 KiB | 1024 | 1017 |
| 800 KiB | 1600 | 1593 |
| Maximum ProDOS volume | 65535 | 65513 |

The name defaults to `UNTITLED`; it must be 1–15 letters, digits or periods
and begin with a letter. Lowercase ASCII letters are converted to uppercase.
The volume timestamp is unspecified (zero), making identical inputs produce
identical bytes. There is no 2MG wrapper, operating system, application,
or boot loader in the image. Mount it as a secondary drive of a running
ProDOS system or open it in a ProDOS image manager to copy files into it.
Copying system files alone does not install the missing boot code.

For existing volumes, use [resize-prodos.py](../scripts/resize-prodos.py).
For hardware SD-card installation see [sd-card-hdd-workflow.md](sd-card-hdd-workflow.md).

Run the host-side tests:

```bash
python3 -m unittest discover -s tests -p 'test_*prodos.py' -v
```

Filesystem layout reference: [ProDOS 8 Technical Reference, Appendix B](https://prodos8.com/docs/techref/file-organization/).
