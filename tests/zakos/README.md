# ZAKOS

Binaries of [ZAKOS](https://github.com/agkaminski/ZAKOS) used by `tests/test_zakos.c`,
built from the commit 00e1f0e with SDCC 4.2.0. ZAKOS has its own license, see its
repository.

To test another version, configure ZAKSIM with `-DZAKSIM_ZAKOS_DIR=<dir>`, where the
directory is a copy of the ZAKOS repository after `./build.sh all`. The floppy disk controller
is chosen by `-DZAKSIM_ZAKOS_FDC=pc8477b`.
