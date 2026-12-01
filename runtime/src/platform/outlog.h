/* Console + log file output (force-included with -include by the windows target, the Linux
 * xbrun target, tee_test and outlog_test): printf/fprintf(stdout|stderr)/vprintf/vfprintf/
 * perror/puts format the text once; each write goes to the original stdout/stderr handle and,
 * when outlog_open opened one, to the log file. No pipes or fd redirection: the console handle is
 * never replaced.
 *
 * Asynchronous by default: a write is copied into a bounded ring and a writer thread does the OS
 * writes, so a thread that logs never waits on the disk (ext4 journal waits, antivirus scans of
 * the log). A full ring drops the line (never blocks) and the next line that fits is preceded by
 * one "[log] N lines dropped" line. Order and bytes are kept. The queued tail is written by
 * exit() (atexit), _exit() (routed through outlog_exit below), outlog_flush() and outlog_panic()
 * (crash paths: drain, then every later write is synchronous). XBRUN_LOG_SYNC=1 in the
 * environment keeps the previous synchronous writes. */
#if !defined(OUTLOG_H) && !defined(__ASSEMBLER__)   /* also force-included into .S files */
#define OUTLOG_H
/* Force-included ahead of each file's own "#define _GNU_SOURCE": the libc headers below must
 * already see it (same empty definition, so the file's own one is a no-op redefinition). */
#if !defined(_WIN32) && !defined(_GNU_SOURCE)
#define _GNU_SOURCE
#endif
#include <stdarg.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#ifdef _WIN32
#include <process.h>
#else
#include <unistd.h>
#endif
#ifdef __cplusplus
extern "C" {
#endif
int outlog_open(const char *path, int append);   /* 0 ok, -1 if the log cannot be opened */
void outlog_write(int to_stderr, const char *buf, size_t n);
int outlog_vfprintf(FILE *s, const char *fmt, va_list ap);
int outlog_fprintf(FILE *s, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
int outlog_printf(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
void outlog_perror(const char *s);
int outlog_puts(const char *s);
/* fflush: on Linux a no-op for stdout/stderr (the runtime's lines never sit in stdio's buffer;
 * the few C++ printf lines are line-buffered). fflush(stdout) on a stream with no pending output
 * made the host glibc seek the log fd by a garbage delta (glibc 2.41+ links FILEs through a
 * field this zig-built 2.34-ABI binary does not size, which leaves stdout's read pointer
 * nonzero), so the log file got gigabyte holes. Other streams and Windows: the real fflush. */
int outlog_fflush(FILE *s);
/* Writes everything queued so far on the calling thread (blocks on the disk: not for hot paths). */
void outlog_flush(void);
/* Crash paths: writes what is queued (bounded waits, safe if another thread died holding a lock)
 * and makes every later write synchronous. */
void outlog_panic(void);
/* _exit with the queued tail written first. */
void outlog_exit(int code) __attribute__((noreturn));
int outlog_is_async(void);
/* Before the first write only (else -1): async 1, 0 sync, -1 from XBRUN_LOG_SYNC; ring_bytes 0 =
 * the default (1 MiB); sink, when set, replaces the OS writes (which: 0 log file, 1 stdout,
 * 2 stderr). For tests. */
int outlog_configure(int async, size_t ring_bytes, void (*sink)(int which, const char *buf, size_t n));
#ifdef __cplusplus
}
#endif
#ifndef OUTLOG_IMPL
#define printf(...) outlog_printf(__VA_ARGS__)
#define fprintf(...) outlog_fprintf(__VA_ARGS__)
#define vprintf(f, ap) outlog_vfprintf(stdout, f, ap)
#define vfprintf(s, f, ap) outlog_vfprintf(s, f, ap)
#define perror(s) outlog_perror(s)
#define puts(s) outlog_puts(s)
#define _exit(c) outlog_exit(c)
#define fflush(s) outlog_fflush(s)
#endif
#endif
