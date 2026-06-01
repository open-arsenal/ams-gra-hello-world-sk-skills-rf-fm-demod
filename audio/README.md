# Runtime Audio Output

This directory is bind-mounted into the container at `/audio`. The runtime writes raw signed 16-bit little-endian mono PCM to the configured `audio_output_path`, usually `/audio/rf-fm-demod.pcm`.

Create a FIFO and start `aplay` on the host before starting the runtime:

```bash
mkdir -p audio
rm -f audio/rf-fm-demod.pcm
mkfifo audio/rf-fm-demod.pcm
aplay -t raw -f S16_LE -c 1 -r 32000 audio/rf-fm-demod.pcm
```

The `-r` value must match `audio_sample_rate_hz` in the runtime config.
