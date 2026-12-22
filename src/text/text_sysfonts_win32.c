/*
 * text_sysfonts_win32.c - the Windows font folder, catalogued from the
 * registry.
 */
#include "ui_mem.h"
#include "text_internal.h"

#include <stdio.h>
#include <string.h>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

static char *utf8_from_wide(const wchar_t *w, int n) {
  int len = WideCharToMultiByte(CP_UTF8, 0, w, n, NULL, 0, NULL, NULL);
  char *s = ui_mem_malloc((size_t)len + 1);
  if (s == NULL)
    return NULL;
  WideCharToMultiByte(CP_UTF8, 0, w, n, s, len, NULL, NULL);
  s[len] = '\0';
  return s;
}

static void catalogue_key(font_db *db, HKEY root, const wchar_t *fonts_dir) {
  HKEY key;
  if (RegOpenKeyExW(root,
                    L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion\\Fonts",
                    0, KEY_READ, &key) != ERROR_SUCCESS)
    return;
  for (DWORD i = 0;; ++i) {
    wchar_t name[512], value[1024];
    DWORD nlen = 512, vbytes = sizeof value, type;
    LONG r = RegEnumValueW(key, i, name, &nlen, NULL, &type, (BYTE *)value,
                           &vbytes);
    if (r == ERROR_NO_MORE_ITEMS)
      break;
    if (r != ERROR_SUCCESS || type != REG_SZ)
      continue;
    value[vbytes / sizeof(wchar_t) < 1024 ? vbytes / sizeof(wchar_t) : 1023] =
        0;
    wchar_t full[1300];
    if (wcschr(value, L'\\') != NULL)
      wcsncpy(full, value, 1299);
    else
      _snwprintf(full, 1299, L"%ls\\%ls", fonts_dir, value);
    full[1299] = 0;
    /* "Segoe UI Bold (TrueType)" -> "segoe ui bold" */
    wchar_t *paren = wcsstr(name, L" (");
    if (paren != NULL)
      *paren = 0;
    char *n8 = utf8_from_wide(name, -1);
    char *p8 = utf8_from_wide(full, -1);
    if (n8 != NULL && p8 != NULL)
      fonts_sys_add(db, n8, p8);
    ui_mem_free(n8);
    ui_mem_free(p8);
  }
  RegCloseKey(key);
}

void fonts_sys_open(font_db *db) {
  wchar_t windir[MAX_PATH], dir[MAX_PATH + 8];
  UINT n = GetWindowsDirectoryW(windir, MAX_PATH);
  if (n == 0 || n >= MAX_PATH)
    wcscpy(windir, L"C:\\Windows");
  _snwprintf(dir, MAX_PATH + 7, L"%ls\\Fonts", windir);
  dir[MAX_PATH + 7] = 0;
  catalogue_key(db, HKEY_LOCAL_MACHINE, dir);
  catalogue_key(db, HKEY_CURRENT_USER, dir);
}

void fonts_sys_close(font_db *db) { (void)db; }

/* Registry names carry the style ("segoe ui bold"): the family is a prefix
 * of whole words. */
int fonts_sys_matches(const char *name, const char *family) {
  size_t fl = strlen(family);
  /* "cambria & cambria math": try each part */
  for (const char *part = name; part != NULL;) {
    if (_strnicmp(part, family, fl) == 0 &&
        (part[fl] == '\0' || part[fl] == ' '))
      return 1;
    part = strstr(part, " & ");
    if (part != NULL)
      part += 3;
  }
  return 0;
}

const char *fonts_sys_alias(font_db *db, const char *g) {
  (void)db;
  static const char *const map[][2] = {
      {"serif", "Times New Roman"}, {"sans-serif", "Arial"},
      {"monospace", "Consolas"},    {"cursive", "Comic Sans MS"},
      {"fantasy", "Impact"},        {"system-ui", "Segoe UI"},
      {"ui-sans-serif", "Segoe UI"}, {"ui-monospace", "Consolas"},
      {"ui-serif", "Times New Roman"}};
  for (size_t i = 0; i < sizeof map / sizeof map[0]; ++i)
    if (_stricmp(g, map[i][0]) == 0)
      return map[i][1];
  return NULL;
}

static const char *const k_fallback[] = {
    "Segoe UI",       "Arial",           "Segoe UI Symbol",
    "Segoe UI Emoji", "Microsoft YaHei", "Yu Gothic",
    "Malgun Gothic",  "Nirmala UI",      "Leelawadee UI",
    "Ebrima",         "Gadugi",          "Microsoft Himalaya",
    "Mongolian Baiti", "Segoe UI Historic", "Microsoft JhengHei",
    "SimSun",         "Tahoma",          "Segoe UI Variable"};

const char *fonts_sys_fallback(font_db *db, uint32_t k, uint32_t cp) {
  (void)db;
  (void)cp;
  return k < sizeof k_fallback / sizeof k_fallback[0] ? k_fallback[k] : NULL;
}
