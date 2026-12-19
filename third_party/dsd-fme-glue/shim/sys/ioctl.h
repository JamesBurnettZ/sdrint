/* For dsd-fme in sdrint: it opens no sound device. */
#ifndef SDRINT_SHIM_IOCTL_H
#define SDRINT_SHIM_IOCTL_H
enum { SNDCTL_DSP_RESET, SNDCTL_DSP_SPEED, SNDCTL_DSP_STEREO, SNDCTL_DSP_SETFMT, SNDCTL_DSP_CHANNELS, AFMT_S16_LE = 16 };
#define ioctl(...) (-1)
#endif
