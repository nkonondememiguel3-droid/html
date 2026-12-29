/*
 * ui_os.h - the operating system, for everything but windows (plat.h) and
 * folder watching (watch.h): locks, condition variables, atomics, threads,
 * the clock, small files and folders. Internal: no public header needs it.
 *
 * Win32 or POSIX, as inline functions over the native calls, so code that
 * must not carry a copy of ui_core (the embedding tests) can use them too.
 * Only os_read_file and os_file_exists (os_file.c) live in ui_core.
 */
#ifndef UI_OS_H
#define UI_OS_H

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#ifdef _WIN32
    #ifndef WIN32_LEAN_AND_MEAN
        #define WIN32_LEAN_AND_MEAN
    #endif

    #include <process.h>
    #include <windows.h>
#else
    #include <dirent.h>
    #include <errno.h>
    #include <pthread.h>
    #include <stdlib.h>
    #include <strings.h>
    #include <sys/stat.h>
    #include <time.h>
    #include <unistd.h>
#endif

#if defined(_MSC_VER)
    #define OS_THREAD_LOCAL __declspec (thread)
#else
    #define OS_THREAD_LOCAL _Thread_local
#endif

/* Room for a path, terminator included. */
#define OS_PATH_MAX 1024

static inline int
os_strnicmp (const char *a, const char *b, size_t n)
{
#ifdef _WIN32
    return _strnicmp (a, b, n);
#else
    return strncasecmp (a, b, n);
#endif
}

/* No limit, for os_cond_wait. */
#define OS_FOREVER 0xFFFFFFFFu

/* Milliseconds of a clock that never goes back. */
static inline uint64_t
os_ticks_ms (void)
{
#ifdef _WIN32
    return GetTickCount64 ();
#else
    struct timespec ts;
    clock_gettime (CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000 + (uint64_t)ts.tv_nsec / 1000000;
#endif
}

static inline void
os_sleep_ms (unsigned ms)
{
#ifdef _WIN32
    Sleep (ms);
#else
    struct timespec ts = { (time_t)(ms / 1000), (long)(ms % 1000) * 1000000 };
    while (nanosleep (&ts, &ts) != 0 && errno == EINTR)
        {
        }
#endif
}

/* locks and condition variables */
/* Zeroed memory is an unlocked lock and an idle condition variable, on
 * Windows and with the pthreads of glibc and musl. */
// clang-format off
#ifdef _WIN32
    typedef SRWLOCK os_lock;
    typedef CONDITION_VARIABLE os_cond;

    static inline void os_lock_init (os_lock *l)
    {
        InitializeSRWLock (l);
    }

    static inline void os_lock_destroy (os_lock *l)
    {
        (void)l;
    }

    static inline void os_lock_acquire (os_lock *l)
    {
        AcquireSRWLockExclusive (l);
    }

    static inline int os_lock_try (os_lock *l)
    {
        return TryAcquireSRWLockExclusive (l) != 0;
    }

    static inline void os_lock_release (os_lock *l)
    {
        ReleaseSRWLockExclusive (l);
    }

    static inline void os_cond_init (os_cond *c)
    {
        InitializeConditionVariable (c);
    }

    static inline void os_cond_destroy (os_cond *c)
    {
        (void)c;
    }

    static inline void os_cond_signal (os_cond *c)
    {
        WakeConditionVariable (c);
    }

    static inline void os_cond_broadcast (os_cond *c)
    {
        WakeAllConditionVariable (c);
    }

    /* Waits up to `ms`; may return early, so callers re-check their condition. */
    static inline void os_cond_wait (os_cond *c, os_lock *l, uint32_t ms)
    {
        SleepConditionVariableSRW (c, l, ms == OS_FOREVER ? INFINITE : ms, 0);
    }

#else
    typedef pthread_mutex_t os_lock;
    typedef pthread_cond_t os_cond;

    static inline void os_lock_init (os_lock *l) { pthread_mutex_init (l, NULL); }

    static inline void os_lock_destroy (os_lock *l) { pthread_mutex_destroy (l); }

    static inline void os_lock_acquire (os_lock *l) { pthread_mutex_lock (l); }

    static inline int os_lock_try (os_lock *l) { return pthread_mutex_trylock (l) == 0; }

    static inline void os_lock_release (os_lock *l) { pthread_mutex_unlock (l); }

    static inline void os_cond_init (os_cond *c) { pthread_cond_init (c, NULL); }

    static inline void os_cond_destroy (os_cond *c) { pthread_cond_destroy (c); }

    static inline void os_cond_signal (os_cond *c) { pthread_cond_signal (c); }

    static inline void os_cond_broadcast (os_cond *c) { pthread_cond_broadcast (c); }

    /* Waits up to `ms`; may return early, so callers re-check their condition. */
    static inline void os_cond_wait (os_cond *c, os_lock *l, uint32_t ms)
    {
        if (ms == OS_FOREVER)
            {
                pthread_cond_wait (c, l);
                return;
            }
        #ifdef __GLIBC__ // setting the system clock must not stretch a timeout

            const clockid_t clock = CLOCK_MONOTONIC;
        #else
            const clockid_t clock = CLOCK_REALTIME;
        #endif

        struct timespec ts;
        clock_gettime (clock, &ts);
        ts.tv_sec += (time_t)(ms / 1000);
        ts.tv_nsec += (long)(ms % 1000) * 1000000;

        if (ts.tv_nsec >= 1000000000)
            {
                ts.tv_nsec -= 1000000000;
                ++ts.tv_sec;
            }
        #ifdef __GLIBC__
            pthread_cond_clockwait (c, l, clock, &ts);
        #else
            pthread_cond_timedwait (c, l, &ts);
        #endif
    }
#endif
// clang-format on

/* atomics (sequentially consistent) */
#ifdef _WIN32
/* Adds and returns the new value. */
static inline long
os_atomic_add (volatile long *v, long n)
{
    return InterlockedAdd (v, n);
}
/* Stores and returns the old value. */
static inline long
os_atomic_swap (volatile long *v, long n)
{
    return InterlockedExchange (v, n);
}
static inline long
os_atomic_load (volatile long *v)
{
    return InterlockedCompareExchange (v, 0, 0);
}
static inline long long
os_atomic_add64 (volatile long long *v, long long n)
{
    return InterlockedAdd64 (v, n);
}
static inline long long
os_atomic_load64 (volatile long long *v)
{
    return InterlockedCompareExchange64 (v, 0, 0);
}
#else
/* Adds and returns the new value. */
static inline long
os_atomic_add (volatile long *v, long n)
{
    return __atomic_add_fetch (v, n, __ATOMIC_SEQ_CST);
}
/* Stores and returns the old value. */
static inline long
os_atomic_swap (volatile long *v, long n)
{
    return __atomic_exchange_n (v, n, __ATOMIC_SEQ_CST);
}
static inline long
os_atomic_load (volatile long *v)
{
    return __atomic_load_n (v, __ATOMIC_SEQ_CST);
}
static inline long long
os_atomic_add64 (volatile long long *v, long long n)
{
    return __atomic_add_fetch (v, n, __ATOMIC_SEQ_CST);
}
static inline long long
os_atomic_load64 (volatile long long *v)
{
    return __atomic_load_n (v, __ATOMIC_SEQ_CST);
}
#endif

/* threads */
/* A thread's function is written
 *   static OS_THREAD_FN(worker, arg) { ...; return 0; } */
#ifdef _WIN32
typedef HANDLE os_thread;
typedef unsigned (__stdcall *os_thread_fn) (void *);
    #define OS_THREAD_FN(name, arg) unsigned __stdcall name (void *arg)

static inline int
os_thread_start (os_thread *t, os_thread_fn fn, void *arg)
{
    *t = (HANDLE)_beginthreadex (NULL, 0, fn, arg, 0, NULL);
    return *t != NULL;
}
static inline void
os_thread_join (os_thread t)
{
    WaitForSingleObject (t, INFINITE);
    CloseHandle (t);
}
static inline unsigned
os_cpu_count (void)
{
    SYSTEM_INFO si;
    GetSystemInfo (&si);
    return si.dwNumberOfProcessors ? si.dwNumberOfProcessors : 1;
}
#else
typedef pthread_t os_thread;
typedef void *(*os_thread_fn) (void *);
    #define OS_THREAD_FN(name, arg) void *name (void *arg)

static inline int
os_thread_start (os_thread *t, os_thread_fn fn, void *arg)
{
    return pthread_create (t, NULL, fn, arg) == 0;
}
static inline void
os_thread_join (os_thread t)
{
    pthread_join (t, NULL);
}
static inline unsigned
os_cpu_count (void)
{
    long n = sysconf (_SC_NPROCESSORS_ONLN);
    return n > 0 ? (unsigned)n : 1;
}
#endif

/* files and folders */
typedef enum os_file_status
{
    OS_FILE_OK = 0,
    OS_FILE_NOT_FOUND,
    OS_FILE_ERROR, /* no access, a folder, too large, an editor holds it... */
    OS_FILE_NOMEM
} os_file_status;

/* Reads a whole file (UTF-8 path) of at most `max` bytes into a block to
 * free with ui_mem_free. It is NUL-terminated past its *len bytes. */
os_file_status os_read_file (const char *path, size_t max, char **data,
                             size_t *len);

/* Files that are not on disk: os_read_file asks `find` first, which gives
 * the file's bytes (they stay valid) or 0. For a program that carries its
 * page inside. Set it before any thread is started. */
typedef int (*os_find_fn) (void *userdata, const char *path, const char **data,
                           size_t *len);
void os_set_files (os_find_fn find, void *userdata);
/* Is there a file (not a folder) at this UTF-8 path? */
int os_file_exists (const char *path);

/* The folder that the running program is in (UTF-8, no slash at the end);
 * 0 if it cannot be told. */
int os_program_folder (char *out, size_t cap);

/* Calls fn for each file and folder in a folder (UTF-8), in no order,
 * without "." and "..". 0 if it cannot be read. */
int os_list_folder (const char *path,
                    void (*fn) (const char *name, int is_folder,
                                void *userdata),
                    void *userdata);

/* A relative path in the form two spellings of one file share: '/'
 * separators, no leading "./", and on Windows, where file names ignore
 * case, lower-case ASCII. */
static inline void
os_path_key (const char *in, char *out, size_t cap)
{
    size_t o = 0;
    while (in[0] == '.' && (in[1] == '/' || in[1] == '\\'))
        in += 2;
    for (; *in && o + 1 < cap; ++in)
        {
            char c = *in == '\\' ? '/' : *in;
#ifdef _WIN32
            if (c >= 'A' && c <= 'Z')
                c = (char)(c - 'A' + 'a');
#endif
            out[o++] = c;
        }
    out[o] = '\0';
}

/* Creates a folder named after `tag`, new to this process and call, among
 * the temporary files. Used by tests and self-tests. */
static inline int
os_make_temp_dir (const char *tag, char *out, size_t cap)
{
    static int serial;
#ifdef _WIN32
    char tmp[MAX_PATH];
    if (GetTempPathA (sizeof tmp, tmp) == 0)
        return 0;
    int n = snprintf (out, cap, "%s%s_%lu_%d", tmp, tag,
                      GetCurrentProcessId (), ++serial);
    return n > 0 && (size_t)n < cap && CreateDirectoryA (out, NULL);
#else
    const char *tmp = getenv ("TMPDIR");
    int n = snprintf (out, cap, "%s/%s_%ld_%d", tmp && *tmp ? tmp : "/tmp",
                      tag, (long)getpid (), ++serial);
    return n > 0 && (size_t)n < cap && mkdir (out, 0700) == 0;
#endif
}

static inline int
os_make_dir (const char *path)
{
#ifdef _WIN32
    return CreateDirectoryA (path, NULL) != 0;
#else
    return mkdir (path, 0700) == 0;
#endif
}

/* Deletes a folder and everything in it. */
static inline void
os_remove_tree (const char *path)
{
    char child[OS_PATH_MAX];
#ifdef _WIN32
    snprintf (child, sizeof child, "%s\\*", path);
    WIN32_FIND_DATAA fd;
    HANDLE h = FindFirstFileA (child, &fd);
    if (h != INVALID_HANDLE_VALUE)
        {
            do
                {
                    if (strcmp (fd.cFileName, ".") == 0
                        || strcmp (fd.cFileName, "..") == 0)
                        continue;
                    snprintf (child, sizeof child, "%s\\%s", path,
                              fd.cFileName);
                    if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
                        os_remove_tree (child);
                    else
                        DeleteFileA (child);
                }
            while (FindNextFileA (h, &fd));
            FindClose (h);
        }
    RemoveDirectoryA (path);
#else
    DIR *d = opendir (path);
    if (d != NULL)
        {
            struct dirent *e;
            while ((e = readdir (d)) != NULL)
                {
                    if (strcmp (e->d_name, ".") == 0
                        || strcmp (e->d_name, "..") == 0)
                        continue;
                    snprintf (child, sizeof child, "%s/%s", path, e->d_name);
                    struct stat st;
                    if (lstat (child, &st) == 0 && S_ISDIR (st.st_mode))
                        os_remove_tree (child);
                    else
                        unlink (child);
                }
            closedir (d);
        }
    rmdir (path);
#endif
}

#endif /* UI_OS_H */

