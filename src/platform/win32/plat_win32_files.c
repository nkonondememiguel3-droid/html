/*
 * plat_win32_files.c - the file dialog of Explorer (IFileOpenDialog).
 */
#define COBJMACROS
#include "plat.h"
#include "plat_internal.h"
#include "ui_mem.h"

#include <windows.h>
#include <objbase.h>
#include <shobjidl.h>
#include <shlobj.h>

#include <string.h>

static WCHAR *widen(const char *s) {
  int n = MultiByteToWideChar(CP_UTF8, 0, s, -1, NULL, 0);
  WCHAR *w = n > 0 ? ui_mem_malloc((size_t)n * sizeof *w) : NULL;
  if (w != NULL)
    MultiByteToWideChar(CP_UTF8, 0, s, -1, w, n);
  return w;
}

static void add_wide(plat_path_list *l, const WCHAR *w) {
  int n = WideCharToMultiByte(CP_UTF8, 0, w, -1, NULL, 0, NULL, NULL);
  char *s = n > 0 ? ui_mem_malloc((size_t)n) : NULL;
  if (s == NULL) {
    l->nomem = 1;
    return;
  }
  WideCharToMultiByte(CP_UTF8, 0, w, -1, s, n, NULL, NULL);
  plat_paths_add(l, s, strlen(s));
  ui_mem_free(s);
}

/* The patterns are written as Windows has them already. */
static void set_filters(IFileOpenDialog *dlg, const plat_pick_files_desc *d) {
  size_t n = (size_t)d->filter_count;
  COMDLG_FILTERSPEC *spec = n > 0 ? ui_mem_calloc(n, sizeof *spec) : NULL;
  if (spec == NULL)
    return;
  int whole = 1;
  for (size_t i = 0; i < n; ++i) {
    spec[i].pszName = widen(d->filters[i].name);
    spec[i].pszSpec = widen(d->filters[i].patterns);
    whole &= spec[i].pszName != NULL && spec[i].pszSpec != NULL;
  }
  if (whole)
    IFileOpenDialog_SetFileTypes(dlg, (UINT)n, spec);
  for (size_t i = 0; i < n; ++i) {
    ui_mem_free((void *)spec[i].pszName);
    ui_mem_free((void *)spec[i].pszSpec);
  }
  ui_mem_free(spec);
}

static void set_folder(IFileOpenDialog *dlg, const char *folder) {
  WCHAR *w = widen(folder);
  IShellItem *item = NULL;
  if (w != NULL && SUCCEEDED(SHCreateItemFromParsingName(
                       w, NULL, &IID_IShellItem, (void **)&item))) {
    IFileOpenDialog_SetFolder(dlg, item);
    IShellItem_Release(item);
  }
  ui_mem_free(w);
}

static void read_results(IFileOpenDialog *dlg, plat_path_list *l) {
  IShellItemArray *items = NULL;
  DWORD n = 0;
  if (FAILED(IFileOpenDialog_GetResults(dlg, &items)))
    return;
  IShellItemArray_GetCount(items, &n);
  for (DWORD i = 0; i < n; ++i) {
    IShellItem *item = NULL;
    WCHAR *path = NULL;
    if (FAILED(IShellItemArray_GetItemAt(items, i, &item)))
      continue;
    if (SUCCEEDED(IShellItem_GetDisplayName(item, SIGDN_FILESYSPATH, &path))) {
      add_wide(l, path);
      CoTaskMemFree(path);
    }
    IShellItem_Release(item);
  }
  IShellItemArray_Release(items);
}

plat_status plat_pick_files(const plat_pick_files_desc *d, char ***paths,
                            size_t *count) {
  if (paths != NULL)
    *paths = NULL;
  if (count != NULL)
    *count = 0;
  if (d == NULL || paths == NULL || count == NULL)
    return PLAT_ERR_INVALID_ARG;
  HRESULT com = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED |
                                         COINIT_DISABLE_OLE1DDE);
  if (FAILED(com))
    return PLAT_ERR_OS;
  plat_path_list l;
  memset(&l, 0, sizeof l);
  IFileOpenDialog *dlg = NULL;
  HRESULT hr = CoCreateInstance(&CLSID_FileOpenDialog, NULL,
                                CLSCTX_INPROC_SERVER, &IID_IFileOpenDialog,
                                (void **)&dlg);
  if (SUCCEEDED(hr)) {
    DWORD options = 0;
    IFileOpenDialog_GetOptions(dlg, &options);
    options |= FOS_FORCEFILESYSTEM | FOS_FILEMUSTEXIST;
    if (d->multiple)
      options |= FOS_ALLOWMULTISELECT;
    IFileOpenDialog_SetOptions(dlg, options);
    WCHAR *title = d->title != NULL ? widen(d->title) : NULL;
    if (title != NULL)
      IFileOpenDialog_SetTitle(dlg, title);
    ui_mem_free(title);
    set_filters(dlg, d);
    if (d->folder != NULL)
      set_folder(dlg, d->folder);
    hr = IFileOpenDialog_Show(dlg, (HWND)d->parent);
    if (SUCCEEDED(hr))
      read_results(dlg, &l);
    else if (hr == HRESULT_FROM_WIN32(ERROR_CANCELLED))
      hr = S_OK;
    IFileOpenDialog_Release(dlg);
  }
  CoUninitialize();
  plat_status st = plat_paths_finish(&l, paths, count);
  return FAILED(hr) ? PLAT_ERR_OS : st;
}
