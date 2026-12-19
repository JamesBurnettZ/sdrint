/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 SDRInt contributors
 *
 * Hand-written libusb config.h for SDRInt's own CMake build of the vendored
 * libusb sources (replaces the autotools-generated config.h).
 * Covers MinGW-w64/Clang and MSVC on Windows, and (untested) Linux/macOS.
 */
#ifndef SDRINT_LIBUSB_CONFIG_H
#define SDRINT_LIBUSB_CONFIG_H

#define ENABLE_LOGGING 1
#define DEFAULT_VISIBILITY /* static library: nothing exported */

#if defined(_WIN32)
#  define PLATFORM_WINDOWS 1
#  if defined(_MSC_VER)
#    define PRINTF_FORMAT(a, b) /**/
#    if (_MSC_VER >= 1900)
#      define _TIMESPEC_DEFINED 1
#    endif
#    pragma warning(disable:4127)
#    pragma warning(disable:4200)
#    pragma warning(disable:4201)
#    pragma warning(disable:4324)
#    pragma warning(disable:4996)
#  else
#    define PRINTF_FORMAT(a, b) __attribute__ ((__format__ (__printf__, a, b)))
#    define HAVE_STDINT_H 1
#    define HAVE_STRING_H 1
#    define HAVE_SYS_TYPES_H 1
#    define HAVE_SYS_TIME_H 1
#    define HAVE_STRUCT_TIMESPEC 1
#  endif
#else
#  define PLATFORM_POSIX 1
#  define PRINTF_FORMAT(a, b) __attribute__ ((__format__ (__printf__, a, b)))
#  define HAVE_STDINT_H 1
#  define HAVE_STRING_H 1
#  define HAVE_SYS_TYPES_H 1
#  define HAVE_SYS_TIME_H 1
#  define HAVE_STRUCT_TIMESPEC 1
#  define HAVE_CLOCK_GETTIME 1
#  define HAVE_NFDS_T 1
#  define HAVE_UNISTD_H 1
#  if defined(__linux__)
#    define _GNU_SOURCE 1
#    define HAVE_EVENTFD 1
#    define HAVE_TIMERFD 1
#    define HAVE_PIPE2 1
#    define HAVE_DECL_EFD_CLOEXEC 1
#    define HAVE_DECL_EFD_NONBLOCK 1
#    define HAVE_DECL_TFD_CLOEXEC 1
#    define HAVE_DECL_TFD_NONBLOCK 1
#    define HAVE_ASM_TYPES_H 1
#  endif
#  if defined(__APPLE__)
#    define HAVE_PTHREAD_THREADID_NP 1
#    define HAVE_IOKIT_USB_IOUSBHOSTFAMILYDEFINITIONS_H 1
#  endif
#endif

#endif
