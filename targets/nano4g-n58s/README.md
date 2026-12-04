# iPod nano (4th generation)

The A1285 uses the `nano4g-n58s` target, an S5L8720 SoC and a 240 × 320
portrait display. An installed Nano boots directly into Linnet.
Use **Remove Linnet** to restore Apple startup. See the
[installation instructions](../../docs/media-manager.md#nano-4g-installation)
and [removal instructions](../../docs/media-manager.md#reinstall-or-remove-linnet).

## Hardware support

Hardware qualification covers one 8 GB A1285 with Toshiba NAND. The write
path admits the `98D594BA` flash family and checks the connected hardware and
storage before writing. Fresh installation is unavailable pending qualification
of per-device NAND retirement checks. Other flash families in the [hardware inventory](nand.toml)
have not been qualified for installation.

The player supports Cover Flow, Notes, Files, and target-specific games. Media
Manager prepares photos for the portrait screen and IPVF video at up to
224 × 168 and 15 fps. Visually dense scenes can drop frames. Both User and
Developer firmware use native Linnet Link for updates and Disk Mode for media.
Startup and storage checks can take several minutes.

## Implementation

| Component | Source |
| --- | --- |
| Board, capabilities and media limits | [Target manifest](target.toml), [board support](board.c) |
| Display and rotation | [LCD driver](lcd.c), [orientation](orientation.c), [presentation](presentation.c) |
| Headphone output | [Audio hardware notes](audio.md) |
| Internal flash and verified file transfers | [Storage](storage.md) |
| Media Manager device controls | [Setup actions](../../tools/studio/media_setup_nano4g.py), [Link and Disk Mode handoff](../../tools/studio/nano4_media_link.py) |
| Installation and recovery | [Install](../../tools/studio/nano4_stock.py), [update](../../tools/studio/nano4_native_update.py), [remove](../../tools/studio/nano4_native_remove.py) |
