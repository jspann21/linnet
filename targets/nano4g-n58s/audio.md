# Nano 4G audio

The [S5L8720 audio adapter](../../hal/s5l8720/audio.c) connects the shared
playback engine to the Nano's headphone output. The adapter configures the
board's serial-audio pins, codec and PCM DMA. The audio render reserve in the
[target manifest](target.toml) gives the player time to refill its buffers
during volume changes, pause, resume and seeking.

Hardware references include the [N58 codec wiring](https://github.com/Rockbox/rockbox/blob/97986f2cdaec1585856d708966858c56f5dedc6b/firmware/target/arm/s5l8702/ipodnano4g/cscodec-nano4g.c)
and [CS42L58 driver](https://github.com/Rockbox/rockbox/blob/97986f2cdaec1585856d708966858c56f5dedc6b/firmware/drivers/audio/cs42l58.c).
