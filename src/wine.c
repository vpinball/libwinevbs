#define COBJMACROS

#include <ntstatus.h>
#define WIN32_NO_STATUS

#include <oleauto.h>
#include <winternl.h>
#include <rpcproxy.h>
#include <shellapi.h>
#include <shlobj.h>
#include "wine/debug.h"

#include <sys/time.h>
#include <unistd.h>
#include <time.h>
#include <sys/stat.h>
#include <dirent.h>
#ifndef _WIN32
#include <sched.h>
#include <fnmatch.h>
#else
static int fnmatch(const char *pattern, const char *string, int flags) {
   (void)flags;
   const char *p = pattern, *s = string;
   while (*p && *s) {
      if (*p == '*') {
         p++;
         if (!*p) return 0;
         while (*s) { if (fnmatch(p, s, 0) == 0) return 0; s++; }
         return 1;
      } else if (*p == '?' || *p == *s) {
         p++; s++;
      } else {
         return 1;
      }
   }
   while (*p == '*') p++;
   return (*p || *s) ? 1 : 0;
}
#endif
#include "libwinevbs.h"
HRESULT WINAPI VBScriptFactory_CreateInstance(IClassFactory*,IUnknown*,REFIID,void**);

/* Codepage used to convert WCHAR paths down to bytes for the POSIX
 * stat/fopen/opendir backing calls in this file. On Linux/macOS the
 * filesystem expects UTF-8; on Windows MinGW the C runtime's POSIX
 * wrappers expect CP_ACP-encoded bytes. Pick accordingly. */
#ifdef _WIN32
# define LIBWINEVBS_PATH_CP CP_ACP
#else
# define LIBWINEVBS_PATH_CP CP_UTF8
#endif

#undef wcsncpy

HINSTANCE hProxyDll = 0;

/* kernelbase.h externs this */
const WCHAR system_dir[] = L".";

const ExtendedProxyFileInfo oleaut32_oaidl_ProxyFileInfo = { 0 };

struct debug_info
{
   unsigned int str_pos;     /* current position in strings buffer */
   unsigned int out_pos;     /* current position in output buffer */
   char       strings[1020]; /* buffer for temporary strings */
   char       output[1020];  /* current output line */
} g_debug_info;

char dbg_buffer[4096] = { 0 };

int WINAPI __wine_dbg_write(const char *str, unsigned int len)
{
   size_t dest_len = strlen(dbg_buffer);
   size_t remaining_len = sizeof(dbg_buffer) - dest_len - 1;

   if (len < remaining_len)
      strncat(dbg_buffer, str, len);
   else {
      strncat(dbg_buffer, str, remaining_len);
      dbg_buffer[sizeof(dbg_buffer) - 1] = '\n';
   }

   char* end = strrchr(dbg_buffer, '\n');

   if (end) {
      *end = '\0';

#ifdef _DEBUG
      libwinevbs_log(LIBWINEVBS_LOG_DEBUG, "%s", dbg_buffer);
#endif

      *dbg_buffer = '\0';
   }

   return 0;
}

static int append_output(struct debug_info *info, const char *str, size_t len)
{
   if (len >= sizeof(info->output) - info->out_pos) {
      __wine_dbg_write(info->output, info->out_pos);
      info->out_pos = 0;
      __wine_dbg_write(str, len);
   }
   memcpy(info->output + info->out_pos, str, len);
   info->out_pos += len;
   return len;
}

const char * __cdecl __wine_dbg_strdup(const char *str)
{
   struct debug_info *info = &g_debug_info;
   unsigned int pos = info->str_pos;
   size_t n = strlen(str) + 1;

   if (pos + n > sizeof(info->strings)) pos = 0;
   info->str_pos = pos + n;
   return memcpy(info->strings + pos, str, n);
}

int __cdecl __wine_dbg_output(const char *str)
{
   struct debug_info *info = &g_debug_info;
   const char *end = strrchr(str, '\n');
   int ret = 0;

   if (end) {
      ret += append_output(info, str, end + 1 - str);
      __wine_dbg_write(info->output, info->out_pos);
      info->out_pos = 0;
      str = end + 1;
   }
   if (*str) ret += append_output(info, str, strlen(str));
   return ret;
}

int __cdecl __wine_dbg_header(enum __wine_debug_class cls, struct __wine_debug_channel *channel,
                        const char *function)
{
   static const char * const classes[] = { "fixme", "err", "warn", "trace" };
   struct debug_info *info = &g_debug_info;
   char *pos = info->output;

   if (!(__wine_dbg_get_channel_flags(channel) & (1 << cls))) return -1;

   if (info->out_pos) return 0;

   if (function && cls < ARRAY_SIZE(classes))
      pos += snprintf(pos, sizeof(info->output) - (pos - info->output), "%s:%s:%s ",
                   classes[cls], channel->name, function);
   info->out_pos = pos - info->output;
   return info->out_pos;
}

unsigned char __cdecl __wine_dbg_get_channel_flags(struct __wine_debug_channel *channel)
{
   //if (!strcmp(channel->name, "vbscript"))
   //{
   //   return (1 << __WINE_DBCL_ERR) | (1 << __WINE_DBCL_TRACE) | (1 << __WINE_DBCL_FIXME);
   //}

   //if (!strcmp(channel->name, "variant"))
   //{
   //   return (1 << __WINE_DBCL_ERR) | (1 << __WINE_DBCL_TRACE) | (1 << __WINE_DBCL_FIXME);
   //}

   //if (!strcmp(channel->name, "scrrun"))
   //{
   //   return (1 << __WINE_DBCL_ERR) | (1 << __WINE_DBCL_TRACE) | (1 << __WINE_DBCL_FIXME);
   //}

   return 0;
}

HRESULT WINAPI CLSIDFromProgID(LPCOLESTR progid, CLSID *clsid)
{
   return 0;
}

HRESULT WINAPI CreateBindCtx(DWORD reserved, IBindCtx **bind_context)
{
   *bind_context = NULL;
   return E_NOTIMPL;
}

BOOL WINAPI DisableThreadLibraryCalls(HMODULE module)
{
   return FALSE;
}

void WINAPI GetLocalTime(SYSTEMTIME *systime)
{
    struct timeval current_time;
    gettimeofday(&current_time, NULL);

    long milliseconds = current_time.tv_usec / 1000;

    time_t current_seconds = current_time.tv_sec;
    struct tm* local_time = localtime(&current_seconds);

    systime->wYear = local_time->tm_year + 1900;
    systime->wMonth = local_time->tm_mon + 1;
    systime->wDayOfWeek = local_time->tm_wday;
    systime->wDay = local_time->tm_mday;
    systime->wHour = local_time->tm_hour;
    systime->wMinute = local_time->tm_min;
    systime->wSecond = local_time->tm_sec;
    systime->wMilliseconds = milliseconds;
}

BOOL WINAPI IsBadStringPtrA(LPCSTR str, UINT_PTR max)
{
   return FALSE;
}

BOOL WINAPI IsBadStringPtrW(LPCWSTR str, UINT_PTR max)
{
   return FALSE;
}

HRESULT WINAPI LoadRegTypeLib(REFGUID rguid, WORD wVerMajor, WORD wVerMinor, LCID lcid, ITypeLib **ppTLib)
{
   *ppTLib = NULL;
   return TYPE_E_LIBNOTREGISTERED;
}

/* oleaut32 IDS_TRUE..IDS_OFF (100-105) from oleaut32.rc, RT_STRING block 7 */
static const WCHAR oleaut32_bool_strings[] =
{
   0, 0, 0, 0,
   4, 'T', 'r', 'u', 'e',
   5, 'F', 'a', 'l', 's', 'e',
   3, 'Y', 'e', 's',
   2, 'N', 'o',
   2, 'O', 'n',
   3, 'O', 'f', 'f'
};

HGLOBAL WINAPI LoadResource(HINSTANCE module, HRSRC rsrc)
{
   return (HGLOBAL)rsrc;
}

LPVOID WINAPI LockResource(HGLOBAL handle)
{
   return handle;
}

HRSRC WINAPI FindResourceExW(HMODULE module, LPCWSTR type, LPCWSTR name, WORD lang)
{
   if (type == (LPCWSTR)RT_STRING && name == MAKEINTRESOURCEW(7))
      return (HRSRC)oleaut32_bool_strings;
   return 0;
}

INT WINAPI LoadStringW(HINSTANCE instance, UINT resource_id, LPWSTR buffer, INT buflen)
{
   return 0;
}

HRESULT WINAPI LoadTypeLib(const OLECHAR *szFile, ITypeLib * *pptLib)
{
   *pptLib = NULL;
   return TYPE_E_CANTLOADLIBRARY;
}

INT WINAPI MessageBoxW(HWND hwnd, LPCWSTR text, LPCWSTR title, UINT type)
{
   return 0;
}

INT WINAPI ShowCursor(BOOL bShow)
{
   static int ref = 0;

   if (bShow)
      ref++;
   else
      ref--;

   return ref;
}

HRESULT WINAPI MkParseDisplayName(LPBC pbc, LPCOLESTR szDisplayName, LPDWORD pchEaten, LPMONIKER *ppmk)
{
   if (pchEaten)
      *pchEaten = 0;
   *ppmk = NULL;
   return MK_E_SYNTAX;
}

void WINAPI GetSystemTime(SYSTEMTIME *systime)
{
    struct timeval current_time;
    gettimeofday(&current_time, NULL);

    time_t current_seconds = current_time.tv_sec;
    struct tm* utc_time = gmtime(&current_seconds);

    systime->wYear = utc_time->tm_year + 1900;
    systime->wMonth = utc_time->tm_mon + 1;
    systime->wDayOfWeek = utc_time->tm_wday;
    systime->wDay = utc_time->tm_mday;
    systime->wHour = utc_time->tm_hour;
    systime->wMinute = utc_time->tm_min;
    systime->wSecond = utc_time->tm_sec;
    systime->wMilliseconds = current_time.tv_usec / 1000;
}

DWORD WINAPI GetVersion(void)
{
   return 0;
}

HGLOBAL WINAPI GlobalAlloc(UINT flags, SIZE_T size)
{
   return malloc(size);
}

HGLOBAL WINAPI GlobalFree(HGLOBAL hMem)
{
   free(hMem);
   return NULL;
}

LPVOID WINAPI GlobalLock(HGLOBAL handle)
{
   return handle;
}

BOOL WINAPI GlobalUnlock(HGLOBAL handle)
{
   return TRUE;
}

HRESULT WINAPI CreateStreamOnHGlobal(HGLOBAL hGlobal, BOOL fDeleteOnRelease, LPSTREAM* ppstm)
{
   return S_OK;
}

void* WINAPI HeapAlloc(HANDLE heap, ULONG flags, SIZE_T size)
{
   return flags & HEAP_ZERO_MEMORY ? calloc(size, 1) : malloc(size);
}

void* WINAPI HeapReAlloc(HANDLE heap, ULONG flags, void *ptr, SIZE_T size)
{
   return realloc(ptr, size);
}

BOOL WINAPI HeapFree(HANDLE heap, ULONG flags, void *ptr)
{
   free(ptr);

   return TRUE;
}

HLOCAL WINAPI LocalFree(HLOCAL handle)
{
   return 0;
}

LPVOID WINAPI CoTaskMemAlloc(SIZE_T size)
{
   return malloc(size);
}

LPVOID WINAPI CoTaskMemRealloc(LPVOID ptr, SIZE_T size)
{
   return NULL;
}

void WINAPI CoTaskMemFree(LPVOID ptr)
{
   free(ptr);
}

HRESULT WINAPI CoGetMalloc(DWORD dwMemContext, LPMALLOC* lpMalloc)
{
   *lpMalloc = NULL;
   return E_NOTIMPL;
}

HRESULT WINAPI CoGetClassObject(REFCLSID rclsid, DWORD clscontext, COSERVERINFO *server_info, REFIID riid, void **obj)
{
   return 0;
}

HRESULT WINAPI CoCreateInstance(REFCLSID rclsid, IUnknown *outer, DWORD cls_context, REFIID riid, void **obj)
{
   MULTI_QI multi_qi = { .pIID = riid };
   HRESULT hr;

   if (!obj)
      return E_POINTER;

   hr = CoCreateInstanceEx(rclsid, outer, cls_context, NULL, 1, &multi_qi);
   *obj = multi_qi.pItf;
   return hr;
}

static void init_multi_qi(DWORD count, MULTI_QI *mqi, HRESULT hr)
{
   ULONG i;

   for (i = 0; i < count; i++)
   {
      mqi[i].pItf = NULL;
      mqi[i].hr = hr;
   }
}

static HRESULT return_multi_qi(IUnknown *unk, DWORD count, MULTI_QI *mqi, BOOL include_unk)
{
   ULONG index = 0, fetched = 0;

   if (include_unk) {
      mqi[0].hr = S_OK;
      mqi[0].pItf = unk;
      index = fetched = 1;
   }

   for (; index < count; index++) {
      mqi[index].hr = IUnknown_QueryInterface(unk, mqi[index].pIID, (void **)&mqi[index].pItf);
      if (mqi[index].hr == S_OK)
         fetched++;
   }

   if (!include_unk)
      IUnknown_Release(unk);

   if (fetched == 0)
      return E_NOINTERFACE;

   return fetched == count ? S_OK : CO_S_NOTALLINTERFACES;
}

static HRESULT com_get_class_object(REFCLSID rclsid, DWORD clscontext, COSERVERINFO *server_info, REFIID riid, void **obj)
{
   return 0;
}

HRESULT WINAPI CoCreateInstanceEx(REFCLSID rclsid, IUnknown *outer, DWORD cls_context, COSERVERINFO *server_info, ULONG count, MULTI_QI *results)
{
   IClassFactory *factory;
   IUnknown *unk = NULL;
   HRESULT hr;

   if (!count || !results)
      return E_INVALIDARG;

   init_multi_qi(count, results, E_NOINTERFACE);

   hr = VBScriptFactory_CreateInstance(factory, outer, results[0].pIID, (void **)&unk);

   if (FAILED(hr))
      return hr;

   return return_multi_qi(unk, count, results, TRUE);
}

BOOL WINAPI FileTimeToSystemTime(const FILETIME *ft, SYSTEMTIME *systime)
{
   return FALSE;
}

DWORD WINAPI GetEnvironmentVariableW(LPCWSTR name, LPWSTR val, DWORD size)
{
   return 0;
}

HMODULE WINAPI GetModuleHandleW(LPCWSTR module)
{
   return 0;
}

HLOCAL WINAPI LocalAlloc(UINT flags, SIZE_T size)
{
   return 0;
}

BOOL WINAPI SystemTimeToFileTime(const SYSTEMTIME *systime, FILETIME *ft)
{
   if (systime == NULL || ft == NULL)
      return FALSE;

   int a = (14 - systime->wMonth) / 12;
   int y = systime->wYear + 4800 - a;
   int m = systime->wMonth + 12 * a - 3;
   int jdn = systime->wDay + (153 * m + 2) / 5 + 365 * y + y / 4 - y / 100 + y / 400 - 32045;
   int daysSince1601 = jdn - 2305813;

   ULONGLONG intervals = daysSince1601 * 24LL * 60 * 60 * 10000000
      + systime->wHour * 60LL * 60 * 10000000
      + systime->wMinute * 60LL * 10000000
      + systime->wSecond * 10000000LL
      + systime->wMilliseconds * 10000LL;

   ft->dwLowDateTime = (DWORD)(intervals & 0xFFFFFFFF);
   ft->dwHighDateTime = (DWORD)(intervals >> 32);

   return TRUE;
}

NTSTATUS WINAPI NtGetNlsSectionPtr(ULONG type, ULONG id, void *unknown, void **ptr, SIZE_T *size)
{
   return 0;
}

LSTATUS WINAPI RegCloseKey(HKEY hkey)
{
   return 0;
}

LSTATUS WINAPI RegCreateKeyExW(HKEY hkey, LPCWSTR name, DWORD reserved, LPWSTR class,
                               DWORD options, REGSAM access, SECURITY_ATTRIBUTES *sa,
                               PHKEY retkey, LPDWORD dispos)
{
   return 0;
}

LSTATUS WINAPI RegEnumKeyExW(HKEY hkey, DWORD index, LPWSTR name, LPDWORD name_len,
                             LPDWORD reserved, LPWSTR class, LPDWORD class_len, FILETIME *ft)
{
   return 0;
}

LSTATUS WINAPI RegEnumValueW(HKEY hkey, DWORD index, LPWSTR value, LPDWORD val_count,
                             LPDWORD reserved, LPDWORD type, LPBYTE data, LPDWORD count)
{
   return 0;
}

LSTATUS WINAPI RegOpenKeyExW(HKEY hkey, LPCWSTR name, DWORD options, REGSAM access, PHKEY retkey)
{
   return 0;
}

LSTATUS WINAPI RegQueryValueExW(HKEY hkey, LPCWSTR name, LPDWORD reserved, LPDWORD type,
                                LPBYTE data, LPDWORD count)
{
   return 0;
}

LONG WINAPI RegSetKeyValueW(HKEY hkey, LPCWSTR subkey, LPCWSTR name, DWORD type, const void *data, DWORD len)
{
   return 0;
}

LSTATUS WINAPI RegSetValueExW(HKEY hkey, LPCWSTR name, DWORD reserved,
                              DWORD type, const BYTE *data, DWORD count)
{
   return 0;
}

void *WINAPI RtlAllocateHeap(HANDLE heap, ULONG flags, SIZE_T size)
{
   return NULL;
}

LONG WINAPI RtlCompareUnicodeStrings(const WCHAR *s1, SIZE_T len1, const WCHAR *s2, SIZE_T len2, BOOLEAN case_insensitive)
{
   SIZE_T len = len1 < len2 ? len1 : len2;

   for (SIZE_T i = 0; i < len; i++) {
      WCHAR c1 = s1[i];
      WCHAR c2 = s2[i];

      /* Like ntdll, fold to upper case (ASCII only) when ignoring case */
      if (case_insensitive) {
         if ((unsigned)(c1 - 'a') <= ('z' - 'a')) c1 -= 'a' - 'A';
         if ((unsigned)(c2 - 'a') <= ('z' - 'a')) c2 -= 'a' - 'A';
      }
      if (c1 != c2)
         return (LONG)c1 - (LONG)c2;
   }

   return len1 < len2 ? -1 : (len1 > len2 ? 1 : 0);
}

static HANDLE crit_self(void)
{
   static __thread char token;
   return (HANDLE)&token;
}

static BOOL crit_try_enter(RTL_CRITICAL_SECTION *crit)
{
   HANDLE self = crit_self();
   HANDLE expected = NULL;

   if (__atomic_load_n(&crit->OwningThread, __ATOMIC_RELAXED) == self) {
      crit->RecursionCount++;
      return TRUE;
   }
   if (!__atomic_compare_exchange_n(&crit->OwningThread, &expected, self, 0, __ATOMIC_ACQUIRE, __ATOMIC_RELAXED))
      return FALSE;
   crit->RecursionCount = 1;
   return TRUE;
}

NTSTATUS WINAPI RtlEnterCriticalSection(RTL_CRITICAL_SECTION *crit)
{
   while (!crit_try_enter(crit)) {
#ifdef _WIN32
      Sleep(0);
#else
      sched_yield();
#endif
   }
   return 0;
}

NTSTATUS WINAPI RtlFindMessage(HMODULE hmod, ULONG type, ULONG lang, ULONG msg_id, const MESSAGE_RESOURCE_ENTRY **ret)
{
   return 0;
}

NTSTATUS WINAPI RtlFormatMessage(const WCHAR *src, ULONG width, BOOLEAN ignore_inserts,
                          BOOLEAN ansi, BOOLEAN is_array, __ms_va_list *args,
                          WCHAR *buffer, ULONG size, ULONG *retsize)
{
   return 0;
}

NTSTATUS WINAPI RtlGUIDFromString(PUNICODE_STRING str, GUID* guid)
{
   return 0;
}

NTSTATUS WINAPI RtlGetLocaleFileMappingAddress(void **ptr, LCID *lcid, LARGE_INTEGER *size)
{
   return 0;
}

BOOLEAN WINAPI RtlFreeHeap(HANDLE heap, ULONG flags, void *ptr)
{
   return FALSE;
}

void WINAPI RtlFreeUnicodeString(UNICODE_STRING *str)
{
}

NTSTATUS WINAPI RtlGetSystemPreferredUILanguages(DWORD flags, ULONG unknown, ULONG *count,
                                      WCHAR *buffer, ULONG *size)
{
   return 0;
}

NTSTATUS WINAPI RtlGetProcessPreferredUILanguages(DWORD flags, ULONG *count, WCHAR *buffer, ULONG *size)
{
   return 0;
}

NTSTATUS WINAPI RtlGetThreadPreferredUILanguages(DWORD flags, ULONG *count, WCHAR *buffer, ULONG *size)
{
   return 0;
}

NTSTATUS WINAPI RtlGetUserPreferredUILanguages(DWORD flags, ULONG unknown, ULONG *count,
                                    WCHAR *buffer, ULONG *size)
{
   return 0;
}

NTSTATUS WINAPI RtlIdnToAscii(DWORD flags, const WCHAR *src, INT srclen, WCHAR *dst, INT *dstlen)
{
   return 0;
}

NTSTATUS WINAPI RtlIdnToNameprepUnicode(DWORD flags, const WCHAR *src, INT srclen,
                               WCHAR *dst, INT *dstlen)
{
   return 0;
}

NTSTATUS WINAPI RtlIdnToUnicode(DWORD flags, const WCHAR *src, INT srclen, WCHAR *dst, INT *dstlen)
{
   return 0;
}

void WINAPI RtlInitCodePageTable(USHORT *ptr, CPTABLEINFO *info)
{
}

void WINAPI RtlInitUnicodeString(UNICODE_STRING *str, const WCHAR *data)
{
}

NTSTATUS WINAPI RtlIsNormalizedString(ULONG form, const WCHAR *str, INT len, BOOLEAN *res)
{
   return 0;
}

NTSTATUS WINAPI RtlLcidToLocaleName(LCID lcid, UNICODE_STRING *name, ULONG flags, BOOLEAN alloc)
{
   return 0;
}

NTSTATUS WINAPI RtlLeaveCriticalSection(RTL_CRITICAL_SECTION *crit)
{
   if (--crit->RecursionCount == 0)
      __atomic_store_n(&crit->OwningThread, NULL, __ATOMIC_RELEASE);
   return 0;
}

NTSTATUS WINAPI RtlMultiByteToUnicodeN(WCHAR *dst, DWORD dstlen, DWORD *reslen,
                              const char *src, DWORD srclen)
{
   return 0;
}

NTSTATUS WINAPI RtlNormalizeString(ULONG form, const WCHAR *src, INT src_len, WCHAR *dst, INT *dst_len)
{
   return 0;
}

ULONG WINAPI RtlNtStatusToDosError(NTSTATUS status)
{
   return 0;
}

NTSTATUS WINAPI RtlQueryTimeZoneInformation(RTL_TIME_ZONE_INFORMATION *ret)
{
   return 0;
}

NTSTATUS WINAPI RtlSetProcessPreferredUILanguages(DWORD flags, PCZZWSTR buffer, ULONG *count)
{
   return 0;
}

NTSTATUS WINAPI RtlSetThreadPreferredUILanguages(DWORD flags, PCZZWSTR buffer, ULONG *count)
{
   return 0;
}

NTSTATUS WINAPI RtlSetTimeZoneInformation(const RTL_TIME_ZONE_INFORMATION *tzinfo)
{
   return 0;
}

NTSTATUS WINAPI RtlpQueryDefaultUILanguage(LANGID *lang, BOOLEAN system)
{
   return 0;
}

VOID WINAPI RtlTimeToTimeFields(const LARGE_INTEGER *liTime, PTIME_FIELDS TimeFields)
{
}

__forceinline unsigned int decode_utf8_char(unsigned char ch, const char **str, const char *strend)
{
   /* number of following bytes in sequence based on first byte value (for bytes above 0x7f) */
   static const char utf8_length[128] =
   {
      0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0, /* 0x80-0x8f */
      0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0, /* 0x90-0x9f */
      0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0, /* 0xa0-0xaf */
      0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0, /* 0xb0-0xbf */
      0,0,1,1,1,1,1,1,1,1,1,1,1,1,1,1, /* 0xc0-0xcf */
      1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1, /* 0xd0-0xdf */
      2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2, /* 0xe0-0xef */
      3,3,3,3,3,0,0,0,0,0,0,0,0,0,0,0  /* 0xf0-0xff */
   };

   /* first byte mask depending on UTF-8 sequence length */
   static const unsigned char utf8_mask[4] = { 0x7f, 0x1f, 0x0f, 0x07 };

   unsigned int len = utf8_length[ch - 0x80];
   unsigned int res = ch & utf8_mask[len];
   const char *end = *str + len;

   if (end > strend)
   {
      *str = end;
      return ~0;
   }
   switch (len)
   {
   case 3:
      if ((ch = end[-3] ^ 0x80) >= 0x40) break;
      res = (res << 6) | ch;
      (*str)++;
      if (res < 0x10) break;
   case 2:
      if ((ch = end[-2] ^ 0x80) >= 0x40) break;
      res = (res << 6) | ch;
      if (res >= 0x110000 >> 6) break;
      (*str)++;
      if (res < 0x20) break;
      if (res >= 0xd800 >> 6 && res <= 0xdfff >> 6) break;
   case 1:
      if ((ch = end[-1] ^ 0x80) >= 0x40) break;
      res = (res << 6) | ch;
      (*str)++;
      if (res < 0x80) break;
      return res;
   }
   return ~0;
}

__forceinline NTSTATUS utf8_mbstowcs(WCHAR *dst, unsigned int dstlen, unsigned int *reslen,
                             const char *src, unsigned int srclen)
{
   unsigned int res;
   NTSTATUS status = STATUS_SUCCESS;
   const char *srcend = src + srclen;
   WCHAR *dstend = dst + dstlen;

   while ((dst < dstend) && (src < srcend))
   {
      unsigned char ch = *src++;
      if (ch < 0x80)  /* special fast case for 7-bit ASCII */
      {
         *dst++ = ch;
         continue;
      }
      if ((res = decode_utf8_char(ch, &src, srcend)) <= 0xffff)
      {
         *dst++ = res;
      }
      else if (res <= 0x10ffff)  /* we need surrogates */
      {
         res -= 0x10000;
         *dst++ = 0xd800 | (res >> 10);
         if (dst == dstend) break;
         *dst++ = 0xdc00 | (res & 0x3ff);
      }
      else
      {
         *dst++ = 0xfffd;
         status = STATUS_SOME_NOT_MAPPED;
      }
   }
   if (src < srcend) status = STATUS_BUFFER_TOO_SMALL;  /* overflow */
   *reslen = dstlen - (dstend - dst);
   return status;
}

__forceinline NTSTATUS utf8_mbstowcs_size(const char *src, unsigned int srclen, unsigned int *reslen)
{
   unsigned int res, len;
   NTSTATUS status = STATUS_SUCCESS;
   const char *srcend = src + srclen;

   for (len = 0; src < srcend; len++)
   {
      unsigned char ch = *src++;
      if (ch < 0x80) continue;
      if ((res = decode_utf8_char(ch, &src, srcend)) > 0x10ffff)
         status = STATUS_SOME_NOT_MAPPED;
      else
         if (res > 0xffff) len++;
   }
   *reslen = len;
   return status;
}

__forceinline int get_utf16(const WCHAR *src, unsigned int srclen, unsigned int *ch)
{
   if (IS_HIGH_SURROGATE(src[0]))
   {
      if (srclen <= 1) return 0;
      if (!IS_LOW_SURROGATE(src[1])) return 0;
      *ch = 0x10000 + ((src[0] & 0x3ff) << 10) + (src[1] & 0x3ff);
      return 2;
   }
   if (IS_LOW_SURROGATE(src[0])) return 0;
   *ch = src[0];
   return 1;
}

__forceinline NTSTATUS utf8_wcstombs_size(const WCHAR *src, unsigned int srclen, unsigned int *reslen)
{
   unsigned int val, len;
   NTSTATUS status = STATUS_SUCCESS;

   for (len = 0; srclen; srclen--, src++)
   {
      if (*src < 0x80) len++;  /* 0x00-0x7f: 1 byte */
      else if (*src < 0x800) len += 2;  /* 0x80-0x7ff: 2 bytes */
      else
      {
         if (!get_utf16(src, srclen, &val))
         {
            val = 0xfffd;
            status = STATUS_SOME_NOT_MAPPED;
         }
         if (val < 0x10000) len += 3; /* 0x800-0xffff: 3 bytes */
         else   /* 0x10000-0x10ffff: 4 bytes */
         {
            len += 4;
            src++;
            srclen--;
         }
      }
   }
   *reslen = len;
   return status;
}

__forceinline NTSTATUS utf8_wcstombs(char *dst, unsigned int dstlen, unsigned int *reslen,
                             const WCHAR *src, unsigned int srclen)
{
   char *end;
   unsigned int val;
   NTSTATUS status = STATUS_SUCCESS;

   for (end = dst + dstlen; srclen; srclen--, src++)
   {
      WCHAR ch = *src;

      if (ch < 0x80)  /* 0x00-0x7f: 1 byte */
      {
         if (dst > end - 1) break;
         *dst++ = ch;
         continue;
      }
      if (ch < 0x800)  /* 0x80-0x7ff: 2 bytes */
      {
         if (dst > end - 2) break;
         dst[1] = 0x80 | (ch & 0x3f);
         ch >>= 6;
         dst[0] = 0xc0 | ch;
         dst += 2;
         continue;
      }
      if (!get_utf16(src, srclen, &val))
      {
         val = 0xfffd;
         status = STATUS_SOME_NOT_MAPPED;
      }
      if (val < 0x10000)  /* 0x800-0xffff: 3 bytes */
      {
         if (dst > end - 3) break;
         dst[2] = 0x80 | (val & 0x3f);
         val >>= 6;
         dst[1] = 0x80 | (val & 0x3f);
         val >>= 6;
         dst[0] = 0xe0 | val;
         dst += 3;
      }
      else   /* 0x10000-0x10ffff: 4 bytes */
      {
         if (dst > end - 4) break;
         dst[3] = 0x80 | (val & 0x3f);
         val >>= 6;
         dst[2] = 0x80 | (val & 0x3f);
         val >>= 6;
         dst[1] = 0x80 | (val & 0x3f);
         val >>= 6;
         dst[0] = 0xf0 | val;
         dst += 4;
         src++;
         srclen--;
      }
   }
   if (srclen) status = STATUS_BUFFER_TOO_SMALL;
   *reslen = dstlen - (end - dst);
   return status;
}

NTSTATUS WINAPI RtlUTF8ToUnicodeN(WCHAR *dst, DWORD dstlen, DWORD *reslen, const char *src, DWORD srclen)
{
   unsigned int ret;
   NTSTATUS status;

   if (!dst)
      status = utf8_mbstowcs_size(src, srclen, &ret);
   else
      status = utf8_mbstowcs(dst, dstlen / sizeof(WCHAR), &ret, src, srclen);

   *reslen = ret * sizeof(WCHAR);
   return status;
}

NTSTATUS WINAPI RtlUnicodeToUTF8N(char *dst, DWORD dstlen, DWORD *reslen, const WCHAR *src, DWORD srclen)
{
   unsigned int ret;
   NTSTATUS status;

   if (!dst)
      status = utf8_wcstombs_size(src, srclen / sizeof(WCHAR), &ret);
   else
      status = utf8_wcstombs(dst, dstlen, &ret, src, srclen / sizeof(WCHAR));

   *reslen = ret;
   return status;
}

UINT WINAPI GetPaletteEntries(HPALETTE palette, UINT start, UINT count, PALETTEENTRY *entries)
{
   return 0;
}

COLORREF WINAPI GetSysColor(INT index)
{
   return 0;
}

__forceinline int wcsnicmp(LPCWSTR str1, LPCWSTR str2, size_t n)
{
   while (n--)
   {
      WCHAR c1 = *str1++;
      WCHAR c2 = *str2++;

      if ((unsigned)(c1 - 'A') <= ('Z' - 'A')) c1 |= 0x20;
      if ((unsigned)(c2 - 'A') <= ('Z' - 'A')) c2 |= 0x20;

      int diff = (int)c1 - (int)c2;
      if (diff || !c1) return diff;
   }

   return 0;
}

__forceinline int wcsicmp(LPCWSTR str1, LPCWSTR str2)
{
   for (;;)
   {
      WCHAR c1 = *str1++;
      WCHAR c2 = *str2++;

      if ((unsigned)(c1 - 'A') <= ('Z' - 'A')) c1 |= 0x20;
      if ((unsigned)(c2 - 'A') <= ('Z' - 'A')) c2 |= 0x20;

      int diff = (int)c1 - (int)c2;
      if (diff || !c1) return diff;
   }
}

__forceinline WCHAR *wcslwr(WCHAR *str)
{
   WCHAR *p;

   for (p = str; *p; p++)
      if ((unsigned)(*p - 'A') <= ('Z' - 'A')) *p |= 0x20;

   return str;
}

__forceinline INT WINAPI lstrcmpA(LPCSTR str1, LPCSTR str2)
{
   return strcmp(str1, str2);
}

__forceinline INT WINAPI lstrcmpiA(LPCSTR str1, LPCSTR str2)
{
   return strcasecmp(str1, str2);
}

INT WINAPI GetSystemMetrics(INT index)
{
   return 0;
}

BOOL WINAPI ScreenToClient(HWND hwnd, POINT *pt)
{
   return TRUE;
}

BOOL WINAPI GetCursorPos(POINT *pt)
{
   return TRUE;
}

UINT WINAPI GetCurrentDirectoryA(UINT buflen, LPSTR buf)
{
   if (!getcwd(buf, buflen))
      return 0;
   return strlen(buf);
}

BOOL WINAPI SetCurrentDirectoryA(LPCSTR buf)
{
   return chdir(buf) == 0;
}

DWORD WINAPI GetModuleFileNameA(HMODULE module, LPSTR filename, DWORD size)
{
   memset(filename, 0, size);
   return 0;
}

INT WINAPI MessageBoxA(HWND hWnd, LPCSTR text, LPCSTR title, UINT type)
{
   libwinevbs_log(LIBWINEVBS_LOG_INFO, "MessageBoxA(): title=%s, text=%s", title, text);

   return 0;
}

VOID WINAPI OutputDebugStringA(LPCSTR text)
{
   libwinevbs_log(LIBWINEVBS_LOG_INFO, "OutputDebugStringA(): text=%s", text);
}

__forceinline DWORD WINAPI CharLowerBuffW(WCHAR *str, DWORD len)
{
   if (!str) return 0; /* YES */
   return LCMapStringW(LOCALE_USER_DEFAULT, LCMAP_LOWERCASE, str, len, str, len);
}

DWORD WINAPI CharLowerBuffA(char *str, DWORD len)
{
   DWORD lenW;
   WCHAR buffer[32];
   WCHAR *strW = buffer;

   if (!str) return 0; /* YES */

   lenW = MultiByteToWideChar(CP_ACP, 0, str, len, NULL, 0);
   if (lenW > ARRAY_SIZE(buffer)) {
      strW = HeapAlloc(GetProcessHeap(), 0, lenW * sizeof(WCHAR));
      if (!strW) return 0;
   }
   MultiByteToWideChar(CP_ACP, 0, str, len, strW, lenW);
   CharLowerBuffW(strW, lenW);
   len = WideCharToMultiByte(CP_ACP, 0, strW, lenW, str, len, NULL, NULL);
   if (strW != buffer) HeapFree(GetProcessHeap(), 0, strW);
   return len;
}

void WINAPI Sleep(DWORD timeout)
{
   usleep(timeout * 1000);
}

WINBASEAPI void WINAPI InitializeCriticalSection(CRITICAL_SECTION *lpCrit)
{
   memset(lpCrit, 0, sizeof(*lpCrit));
   lpCrit->LockCount = -1;
}

WINBASEAPI void WINAPI LeaveCriticalSection(CRITICAL_SECTION *lpCrit)
{
   RtlLeaveCriticalSection(lpCrit);
}

WINBASEAPI void WINAPI EnterCriticalSection(CRITICAL_SECTION *lpCrit)
{
   RtlEnterCriticalSection(lpCrit);
}

WINBASEAPI void WINAPI DeleteCriticalSection(CRITICAL_SECTION *lpCrit)
{
}

WINBASEAPI BOOL WINAPI TryEnterCriticalSection(CRITICAL_SECTION *lpCrit)
{
   return crit_try_enter(lpCrit);
}

HRESULT WINAPI CreateProxyFromTypeInfo(ITypeInfo *typeinfo, IUnknown *outer, REFIID iid, IRpcProxyBuffer **proxy, void **obj)
{
   return S_OK;
}

HRESULT WINAPI CreateStubFromTypeInfo(ITypeInfo *typeinfo, REFIID iid, IUnknown *server, IRpcStubBuffer **stub)
{
   return S_OK;
}

BOOL WINAPI FindActCtxSectionGuid(DWORD flags, const GUID *ext_guid, ULONG id, const GUID *guid, PACTCTX_SECTION_KEYED_DATA info)
{
   return FALSE;
}

BOOL WINAPI IsWow64Process(HANDLE process, PBOOL wow64)
{
   return FALSE;
}

LSTATUS WINAPI RegOpenKeyExA(HKEY hkey, LPCSTR name, DWORD options, REGSAM access, PHKEY retkey)
{
   return STATUS_SUCCESS;
}

LSTATUS WINAPI RegQueryValueA(HKEY hkey, LPCSTR name, LPSTR data, LPLONG count)
{
   return STATUS_SUCCESS;
}

LSTATUS WINAPI RegQueryValueExA(HKEY hkey, LPCSTR name, LPDWORD reserved, LPDWORD type, LPBYTE data, LPDWORD count)
{
   return STATUS_SUCCESS;
}

BOOL WINAPI CloseHandle(HANDLE handle)
{
   if (handle)
   {
      fclose(handle);
      return TRUE;
   }
   return FALSE;
}

BOOL WINAPI CopyFileW(LPCWSTR lpExistingFileName, LPCWSTR lpNewFileName, BOOL bFailIfExists)
{
   return 0;
}

BOOL WINAPI CreateDirectoryW(LPCWSTR lpPathName, LPSECURITY_ATTRIBUTES lpSecurityAttributes)
{
   CHAR szPathName[MAX_PATH];
   int wlen = wcslen(lpPathName);
   /* Linux/macOS filesystems use UTF-8 paths; CP_ACP can't represent
    * non-ASCII (e.g. U+2013 EN DASH appears in Unicode-named files
    * users have on disk). Use CP_UTF8 so the Win32 wide path round-trips
    * to the underlying POSIX call faithfully. FindFirstFileW already
    * does this -- the other shims should too. The byte count differs
    * from the WCHAR count for non-ASCII, so use the returned length to
    * NUL-terminate and to drive the '\\' -> '/' rewrite. */
   int blen = WideCharToMultiByte(LIBWINEVBS_PATH_CP, 0, lpPathName, wlen, szPathName, sizeof(szPathName) - 1, NULL, NULL);
   if (blen < 0) blen = 0;
   szPathName[blen] = '\0';

   for (int i = 0; i < blen; ++i) {
      if (szPathName[i] == '\\')
         szPathName[i] = '/';
   }

#ifdef _WIN32
   return mkdir(szPathName) == 0;
#else
   return mkdir(szPathName, S_IRWXU | S_IRGRP | S_IXGRP | S_IROTH | S_IXOTH) == 0;
#endif
}

#ifndef _WIN32
/* Native Linux/macOS filesystems are case-sensitive; Win32 callers
 * (and VBScript/COM code that mirrors Win32 path semantics) expect
 * case-insensitive lookup. Resolve `path` in place by walking the
 * parent components case-insensitively via opendir/strcasecmp.
 * Returns 1 on success, 0 on miss. */
static int resolve_path_ci(char *path)
{
   struct stat st;
   if (stat(path, &st) == 0)
      return 1;

   char *slash = strrchr(path, '/');
   const char *child;
   const char *parent;
   if (!slash) {
      child = path;
      parent = ".";
   } else if (slash == path) {
      /* root */
      return 0;
   } else {
      *slash = '\0';
      if (!resolve_path_ci(path)) {
         *slash = '/';
         return 0;
      }
      child = slash + 1;
      parent = path;
   }

   DIR *dir = opendir(parent);
   if (!dir) {
      if (slash) *slash = '/';
      return 0;
   }
   struct dirent *ent;
   int found = 0;
   while ((ent = readdir(dir)) != NULL) {
      if (strcasecmp(ent->d_name, child) == 0) {
         /* Replace child component with actual on-disk casing. */
         if (slash) {
            *slash = '/';
            strcpy(slash + 1, ent->d_name);
         } else {
            strcpy(path, ent->d_name);
         }
         found = 1;
         break;
      }
   }
   closedir(dir);
   if (!found && slash) *slash = '/';
   return found;
}
#else
static int resolve_path_ci(char *path)
{
   struct stat st;
   return stat(path, &st) == 0;
}
#endif

HANDLE WINAPI CreateFileW(LPCWSTR lpFileName, DWORD dwDesiredAccess, DWORD dwShareMode, LPSECURITY_ATTRIBUTES lpSecurityAttributes, DWORD dwCreationDisposition, DWORD dwFlagsAndAttributes, HANDLE hTemplateFile)
{
   CHAR szFileName[MAX_PATH];
   int wlen = wcslen(lpFileName);
   int blen = WideCharToMultiByte(LIBWINEVBS_PATH_CP, 0, lpFileName, wlen, szFileName, sizeof(szFileName) - 1, NULL, NULL);
   if (blen < 0) blen = 0;
   szFileName[blen] = '\0';

   for (int i = 0; i < blen; ++i) {
      if (szFileName[i] == '\\')
         szFileName[i] = '/';
   }

   /* Allow case-insensitive lookup of an existing file (mirrors the
    * NTFS-emulation lookups wineprefix does for tables). Only useful
    * for OPEN_EXISTING-style opens; for CREATE we leave the path as
    * given so the new file gets the requested casing. */
   if (dwCreationDisposition == OPEN_EXISTING || dwCreationDisposition == OPEN_ALWAYS)
      resolve_path_ci(szFileName);

   FILE* fp = NULL;
   char mode[3] = { 0 };

   if (dwDesiredAccess == GENERIC_READ)
      mode[0] = 'r';
   else if (dwDesiredAccess == GENERIC_WRITE)
      mode[0] = 'w';
   else {
      mode[0] = 'r';
      mode[1] = '+';
   }

   switch(dwCreationDisposition) {
      case CREATE_NEW:
      {
         FILE* file_tmp = fopen(szFileName, "r");
         if (file_tmp)
            fclose(file_tmp);
         else
            fp = fopen(szFileName, "w");
      }
      break;
      case CREATE_ALWAYS:
         fp = fopen(szFileName, "w");
         break;
      case OPEN_EXISTING:
      {
         FILE* file_tmp = fopen(szFileName, "r");
         if (file_tmp) {
            fclose(file_tmp);
            fp = fopen(szFileName, mode);
         }
      }
      break;
      case OPEN_ALWAYS:
         fp = fopen(szFileName, "a+");
         break;
      case TRUNCATE_EXISTING:
      {
         FILE* file_tmp = fopen(szFileName, "r");
         if (file_tmp) {
            fclose(file_tmp);
            fp = fopen(szFileName, "w");
         }
      }
      break;
      default:
         break;
    }

   if (!fp)
      fp = INVALID_HANDLE_VALUE;

   return fp;
}

BOOL WINAPI DeleteFileW(LPCWSTR lpFileName)
{
   return 0;
}

BOOL WINAPI FileTimeToLocalFileTime(const FILETIME *lpFileTime, LPFILETIME lpLocalFileTime)
{
   return 0;
}

typedef struct {
   DIR *dir;
   WCHAR search_path[MAX_PATH];
   char dir_path[MAX_PATH];
   char pattern[MAX_PATH];
} find_handle;

static void fill_find_data(const char *dir_path, const char *filename, WIN32_FIND_DATAW *data)
{
   memset(data, 0, sizeof(*data));
   data->dwFileAttributes = FILE_ATTRIBUTE_NORMAL;

   char full_path[2 * MAX_PATH];
   struct stat st;
   snprintf(full_path, sizeof(full_path), "%s/%s", dir_path, filename);
   if (stat(full_path, &st) == 0) {
      if (S_ISDIR(st.st_mode))
         data->dwFileAttributes = FILE_ATTRIBUTE_DIRECTORY;
      else if (S_ISREG(st.st_mode)) {
         ULONGLONG size = (ULONGLONG)st.st_size;
         data->nFileSizeLow = (DWORD)(size & 0xffffffff);
         data->nFileSizeHigh = (DWORD)(size >> 32);
      }
   }

   int wlen = MultiByteToWideChar(CP_UTF8, 0, filename, -1, data->cFileName, MAX_PATH);
   if (wlen <= 0 || wlen > MAX_PATH)
      data->cFileName[MAX_PATH - 1] = 0;
}

BOOL WINAPI FindClose(HANDLE hFindFile)
{
   find_handle *handle = (find_handle *)hFindFile;
   if (!handle)
      return FALSE;

   if (handle->dir)
      closedir(handle->dir);

   free(handle);
   return TRUE;
}

HANDLE WINAPI FindFirstFileW(LPCWSTR lpFileName, LPWIN32_FIND_DATAW lpFindFileData)
{
   if (!lpFileName || !lpFindFileData)
      return INVALID_HANDLE_VALUE;

   WCHAR pathW[MAX_PATH];
   wcsncpy(pathW, lpFileName, MAX_PATH);
   WCHAR *lastSlash = wcsrchr(pathW, L'\\');
   WCHAR *lastFwd = wcsrchr(pathW, L'/');
   if (!lastSlash || (lastFwd && lastFwd > lastSlash)) lastSlash = lastFwd;

   WCHAR *patternW = NULL;
   if (lastSlash) {
      *lastSlash = 0;
      patternW = lastSlash + 1;
   }
   else {
      wcscpy(pathW, L".");
      patternW = (WCHAR *)lpFileName;
   }

   char path[MAX_PATH];
   char pattern[MAX_PATH];
   WideCharToMultiByte(LIBWINEVBS_PATH_CP, 0, pathW, -1, path, sizeof(path), NULL, NULL);
   WideCharToMultiByte(LIBWINEVBS_PATH_CP, 0, patternW, -1, pattern, sizeof(pattern), NULL, NULL);

   for (int i = 0; path[i]; ++i)
      if (path[i] == '\\') path[i] = '/';

   /* A bare drive prefix like "Z:" is not a valid POSIX path; opendir
    * fails on it. Treat it as the drive root so component-by-component
    * walks (e.g. FSO GetAbsolutePathName) resolve. */
   size_t plen = strlen(path);
   if (plen == 2 && path[1] == ':') {
      path[2] = '/';
      path[3] = '\0';
   }

   DIR *dir = opendir(path);
   if (!dir && resolve_path_ci(path))
      dir = opendir(path);
   if (!dir)
      return INVALID_HANDLE_VALUE;

   find_handle *handle = calloc(1, sizeof(find_handle));
   handle->dir = dir;
   wcsncpy(handle->search_path, lpFileName, MAX_PATH);
   lstrcpynA(handle->dir_path, path, MAX_PATH);
   lstrcpynA(handle->pattern, pattern, MAX_PATH);

   /* A name without wildcards is looked up as it is: '[' is an ordinary
    * character in a Win32 name but not for fnmatch, and the case does not
    * have to match. */
   if (pattern[0] && strcmp(pattern, ".") && strcmp(pattern, "..") && !strpbrk(pattern, "*?")) {
      char full_path[2 * MAX_PATH];
      snprintf(full_path, sizeof(full_path), "%s/%s", path, pattern);
      if (resolve_path_ci(full_path)) {
         fill_find_data(path, strrchr(full_path, '/') + 1, lpFindFileData);
         closedir(dir);
         handle->dir = NULL;
         return (HANDLE)handle;
      }
   }

   struct dirent *entry;
   while ((entry = readdir(dir)) != NULL) {
      if (entry->d_name[0] == '.') continue;
      if (fnmatch(handle->pattern, entry->d_name, 0) != 0) continue;

      fill_find_data(path, entry->d_name, lpFindFileData);
      return (HANDLE)handle;
   }

   closedir(dir);
   free(handle);
   return INVALID_HANDLE_VALUE;
}

BOOL WINAPI FindNextFileW(HANDLE hFindFile, LPWIN32_FIND_DATAW lpFindFileData)
{
   find_handle *handle = (find_handle *)hFindFile;
   if (!handle || !handle->dir || !lpFindFileData)
      return FALSE;

   struct dirent *entry;
   while ((entry = readdir(handle->dir)) != NULL) {
      if (entry->d_name[0] == '.') continue;
      if (fnmatch(handle->pattern, entry->d_name, 0) != 0) continue;

      fill_find_data(handle->dir_path, entry->d_name, lpFindFileData);
      return TRUE;
   }

   return FALSE;
}

BOOL WINAPI GetDiskFreeSpaceExW(LPCWSTR lpDirectoryName, PULARGE_INTEGER lpFreeBytesAvailableToCaller, PULARGE_INTEGER lpTotalNumberOfBytes, PULARGE_INTEGER lpTotalNumberOfFreeBytes)
{
   return 0;
}

UINT WINAPI GetDriveTypeW(LPCWSTR lpRootPathName)
{
   return 0;
}

BOOL WINAPI GetFileAttributesExW(LPCWSTR lpFileName, GET_FILEEX_INFO_LEVELS fInfoLevelId, LPVOID lpFileInformation)
{
   return 0;
}

DWORD WINAPI GetFileAttributesW(LPCWSTR lpFileName)
{
   DWORD status = INVALID_FILE_ATTRIBUTES;
   CHAR szFileName[MAX_PATH];
   int wlen = wcslen(lpFileName);
   int blen = WideCharToMultiByte(LIBWINEVBS_PATH_CP, 0, lpFileName, wlen, szFileName, sizeof(szFileName) - 1, NULL, NULL);
   if (blen < 0) blen = 0;
   szFileName[blen] = '\0';

   for (int i = 0; i < blen; ++i) {
      if (szFileName[i] == '\\')
         szFileName[i] = '/';
   }

   if (blen > 0 && szFileName[blen-1] == '/')
      szFileName[blen-1] = '\0';

   struct stat statbuf;
   if (stat(szFileName, &statbuf) != 0 && resolve_path_ci(szFileName))
      stat(szFileName, &statbuf);
   if (!stat(szFileName, &statbuf)) {
      status = 0;
      if (S_ISDIR(statbuf.st_mode))
         status |= FILE_ATTRIBUTE_DIRECTORY;
      if (S_ISREG(statbuf.st_mode))
         status |= FILE_ATTRIBUTE_NORMAL;
   }
   return status;
}

BOOL WINAPI GetFileSizeEx(HANDLE hFile, PLARGE_INTEGER lpFileSize)
{
   struct stat buffer;
   if (!fstat(fileno(hFile), &buffer)) {
      lpFileSize->QuadPart = buffer.st_size;
      return TRUE;
   }
   return FALSE;
}

DWORD WINAPI GetFullPathNameW(LPCWSTR lpFileName, DWORD nBufferLength, LPWSTR lpBuffer, LPWSTR *lpFilePart)
{
   /* Win32 semantics: if the buffer is too small (or NULL), return the
    * required size including the NUL; on success, return the number of
    * characters copied, excluding the NUL. */
   WCHAR cwdW[4096];
   const WCHAR *src = lpFileName;
   BOOL is_cwd = FALSE;

   if (!lpFileName)
      return 0;

   if (wcscmp(lpFileName, L".") == 0) {
      char cwd[4096];
      if (!getcwd(cwd, sizeof(cwd))) return 0;
      if (MultiByteToWideChar(LIBWINEVBS_PATH_CP, 0, cwd, -1, cwdW, ARRAY_SIZE(cwdW)) <= 0) return 0;
      src = cwdW;
      is_cwd = TRUE;
   }

   DWORD len = wcslen(src);
   if (!lpBuffer || nBufferLength <= len)
      return len + 1;

   memcpy(lpBuffer, src, (len + 1) * sizeof(WCHAR));

   if (lpFilePart) {
      if (is_cwd)
         *lpFilePart = NULL;
      else {
         WCHAR *ptr = wcsrchr(lpBuffer, L'\\');
         WCHAR *ptrSlash = wcsrchr(lpBuffer, L'/');
         if (!ptr || (ptrSlash && ptrSlash > ptr))
            ptr = ptrSlash;
         if (ptr)
            *lpFilePart = ptr + 1;
      }
   }
   return len;
}

DWORD WINAPI GetLogicalDrives(void)
{
   return 0;
}

DWORD WINAPI GetShortPathNameW(LPCWSTR lpszLongPath, LPWSTR lpszShortPath, DWORD cchBuffer)
{
   if (!lpszLongPath) return 0;
   DWORD len = wcslen(lpszLongPath);
   if (lpszShortPath && cchBuffer > len) {
      wcscpy(lpszShortPath, lpszLongPath);
      return len;
   }
   return len + 1;
}

UINT WINAPI GetSystemDirectoryW(LPWSTR lpBuffer, UINT uSize)
{
   return 0;
}

DWORD WINAPI GetTempPathW(DWORD nBufferLength, LPWSTR lpBuffer)
{
   return 0;
}

BOOL WINAPI GetVolumeInformationW(LPCWSTR lpRootPathName, LPWSTR lpVolumeNameBuffer, DWORD nVolumeNameSize, LPDWORD lpVolumeSerialNumber, LPDWORD lpMaximumComponentLength, LPDWORD lpFileSystemFlags, LPWSTR lpFileSystemNameBuffer, DWORD nFileSystemNameSize)
{
   return 0;
}

UINT WINAPI GetWindowsDirectoryW(LPWSTR lpBuffer, UINT uSize)
{
   return 0;
}

BOOL WINAPI IsTextUnicode(const void *lpv, int iSize, LPINT lpiResult)
{
   return 0;
}

BOOL WINAPI MoveFileW(LPCWSTR lpExistingFileName, LPCWSTR lpNewFileName)
{
   return 0;
}

HRESULT WINAPI PathAllocCombine(const WCHAR *path1, const WCHAR *path2, DWORD flags, WCHAR **out)
{
   return 0;
}

BOOL WINAPI ReadFile(HANDLE hFile, LPVOID lpBuffer, DWORD nNumberOfBytesToRead, LPDWORD lpNumberOfBytesRead, LPOVERLAPPED lpOverlapped)
{
   *lpNumberOfBytesRead = (DWORD)fread(lpBuffer, 1, nNumberOfBytesToRead, hFile);
   return ferror(hFile) ? FALSE : TRUE;
}

BOOL WINAPI RemoveDirectoryW(LPCWSTR lpPathName)
{
   return 0;
}

BOOL WINAPI SetFileAttributesW(LPCWSTR lpFileName, DWORD dwFileAttributes)
{
   return 0;
}

BOOL WINAPI SetFilePointerEx(HANDLE hFile, LARGE_INTEGER liDistanceToMove, PLARGE_INTEGER lpNewFilePointer, DWORD dwMoveMethod)
{
   /* File handles are stdio FILE*s (see CreateFileW) */
   static const int whence[] = { SEEK_SET, SEEK_CUR, SEEK_END };
#ifdef _WIN32
   /* off_t is 32-bit on MinGW */
   __int64 pos;
#define file_seek _fseeki64
#define file_tell _ftelli64
#else
   off_t pos;
#define file_seek fseeko
#define file_tell ftello
#endif

   if (!hFile || hFile == INVALID_HANDLE_VALUE || dwMoveMethod > FILE_END)
      return FALSE;
   if (file_seek((FILE *)hFile, liDistanceToMove.QuadPart, whence[dwMoveMethod]) != 0)
      return FALSE;
   if (lpNewFilePointer) {
      if ((pos = file_tell((FILE *)hFile)) < 0)
         return FALSE;
      lpNewFilePointer->QuadPart = pos;
   }
#undef file_seek
#undef file_tell
   return TRUE;
}

DWORD WINAPI SetFilePointer(HANDLE hFile, LONG lDistanceToMove, LPLONG lpDistanceToMoveHigh, DWORD dwMoveMethod)
{
   LARGE_INTEGER dist, pos;

   dist.QuadPart = lpDistanceToMoveHigh
      ? (LONGLONG)(((ULONGLONG)(DWORD)*lpDistanceToMoveHigh << 32) | (DWORD)lDistanceToMove)
      : lDistanceToMove;
   if (!SetFilePointerEx(hFile, dist, &pos, dwMoveMethod))
      return INVALID_SET_FILE_POINTER;
   if (lpDistanceToMoveHigh)
      *lpDistanceToMoveHigh = pos.u.HighPart;
   return pos.u.LowPart;
}

BOOL WINAPI WriteFile(HANDLE hFile, LPCVOID lpBuffer, DWORD nNumberOfBytesToWrite, LPDWORD lpNumberOfBytesWritten, LPOVERLAPPED lpOverlapped)
{
   size_t written = nNumberOfBytesToWrite ? fwrite(lpBuffer, 1, nNumberOfBytesToWrite, hFile) : 0;

   if (lpNumberOfBytesWritten)
      *lpNumberOfBytesWritten = (DWORD)written;
   return written == nNumberOfBytesToWrite;
}

BOOL WINAPI VerQueryValueW(LPCVOID pBlock, LPCWSTR lpSubBlock,
                        LPVOID * lplpBuffer, PUINT puLen)
{
   return 0;
}

DWORD WINAPI GetFileVersionInfoSizeW(LPCWSTR filename, LPDWORD handle)
{
   return 0;
}

BOOL WINAPI GetFileVersionInfoW(LPCWSTR filename, DWORD handle, DWORD datasize, LPVOID data)
{
   return 0;
}

ULONGLONG WINAPI GetTickCount64()
{
   struct timespec ts;
   /* Count time spent suspended, as Windows does: on Linux, CLOCK_MONOTONIC
    * stops during suspend, but CLOCK_BOOTTIME doesn't */
#ifdef CLOCK_BOOTTIME
   if (clock_gettime(CLOCK_BOOTTIME, &ts) != 0)
#endif
      clock_gettime(CLOCK_MONOTONIC, &ts);
   return (ULONGLONG)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

DWORD WINAPI GetTickCount()
{
   return (DWORD)GetTickCount64();
}

LCID WINAPI GetThreadLocale(void)
{
   return 0;
}

NTSTATUS WINAPI NtQuerySystemTime(PLARGE_INTEGER now)
{
   return 0;
}

LSTATUS WINAPI RegLoadMUIStringW(HKEY p1, LPCWSTR p2, LPWSTR p3, DWORD p4, LPDWORD p5, DWORD p6, LPCWSTR p7)
{
   return 0;
}

NTSTATUS WINAPI RtlQueryDynamicTimeZoneInformation(RTL_DYNAMIC_TIME_ZONE_INFORMATION* p1)
{
   return 0;
}

PVOID WINAPI RtlReAllocateHeap(HANDLE p1, ULONG p2, PVOID p3, SIZE_T p4)
{
   return 0;
}

/* RtlGenRandom */

BOOLEAN WINAPI SystemFunction036(PVOID p1, ULONG p2)
{
   return 0;
}

HICON WINAPI CopyIcon(HICON p1)
{
   return 0;
}

HRESULT WINAPI CreateItemMoniker(LPCOLESTR lpszDelim, LPCOLESTR  lpszItem, LPMONIKER* ppmk)
{
   return 0;
}

HRESULT WINAPI GetRunningObjectTable(DWORD reserved, LPRUNNINGOBJECTTABLE *pprot)
{
   return 0;
}

HRESULT WINAPI OLEAUTPS_DllRegisterServer()
{
   return 0;
}

HRESULT WINAPI OLEAUTPS_DllUnregisterServer()
{
   return 0;
}

INT WINAPI StringFromGUID2(REFGUID id, LPOLESTR str, INT cmax)
{
   return 0;
}

HRESULT WINAPI CoRegisterClassObject(REFCLSID rclsid,LPUNKNOWN pUnk,DWORD dwClsContext,DWORD flags,LPDWORD lpdwRegister)
{
   return 0;
}

HRESULT WINAPI CoRevokeClassObject(DWORD dwRegister)
{
   return 0;
}

HDC WINAPI CreateDCW(LPCWSTR p1, LPCWSTR p2, LPCWSTR p3, const DEVMODEW* p4)
{
   return 0;
}

LRESULT WINAPI DispatchMessageW(const MSG* p1)
{
   return 0;
}

HDC WINAPI GetDC(HWND p1)
{
   return 0;
}

INT WINAPI GetDeviceCaps(HDC p1, INT p2)
{
   return 0;
}

BOOL WINAPI GetMessageW(LPMSG p1, HWND p2, UINT p3, UINT p4)
{
   return 0;
}

DWORD WINAPI GetModuleFileNameW(HMODULE p1, LPWSTR p2, DWORD p3)
{
   return 0;
}

DWORD WINAPI MsgWaitForMultipleObjects(DWORD p1, const HANDLE* p2, BOOL p3, DWORD p4, DWORD p5)
{
   return 0;
}

LSTATUS WINAPI RegDeleteKeyW(HKEY p1, LPCWSTR p2)
{
   return 0;
}

INT WINAPI ReleaseDC(HWND p1, HDC p2)
{
   return 0;
}

BOOL WINAPI TranslateMessage(const MSG* p1)
{
   return 0;
}

HRESULT WINAPI UnRegisterTypeLib(REFGUID p1, WORD p2, WORD p3, LCID p4, SYSKIND p5)
{
   return 0;
}

ULONG WINAPI CStdStubBuffer_AddRef(IRpcStubBuffer* This)
{
   return 0;
}

HRESULT WINAPI CStdStubBuffer_QueryInterface(IRpcStubBuffer* This, REFIID riid, void **ppvObject)
{
   return 0;
}

HRESULT WINAPI CStdStubBuffer_Connect(IRpcStubBuffer* This, IUnknown *pUnkServer)
{
   return 0;
}

void WINAPI CStdStubBuffer_Disconnect(IRpcStubBuffer* This)
{
}

HRESULT WINAPI CStdStubBuffer_Invoke(IRpcStubBuffer* This, RPCOLEMESSAGE* pRpcMsg, IRpcChannelBuffer* pRpcChannelBuffer)
{
   return 0;
}

IRpcStubBuffer* WINAPI CStdStubBuffer_IsIIDSupported(IRpcStubBuffer* This, REFIID riid)
{
   return NULL;
}

ULONG WINAPI CStdStubBuffer_CountRefs(IRpcStubBuffer* This)
{
   return 0;
}

HRESULT WINAPI CStdStubBuffer_DebugServerQueryInterface(IRpcStubBuffer* This, void **ppv)
{
   return 0;
}

void WINAPI CStdStubBuffer_DebugServerRelease(IRpcStubBuffer* This, void * pv)
{
}

HRESULT WINAPI OLEAUTPS_DllGetClassObject(REFCLSID p1, REFIID p2, LPVOID * p3)
{
   return 0;
}

#include <initguid.h>

DEFINE_GUID(CLSID_StdComponentCategoriesMgr, 0x0002e005, 0x00, 0x00, 0xc0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x46);
DEFINE_GUID(IID_ICatRegister, 0x0002e012, 0x0000, 0x0000, 0xc0,0x00, 0x00,0x00,0x00,0x00,0x00,0x46);

DEFINE_GUID(CLSID_ShellLink, 0x00021401, 0x0000, 0x0000, 0xc0,0x00, 0x00,0x00,0x00,0x00,0x00,0x46);
DEFINE_GUID(IID_IShellLinkW, 0x000214f9, 0x0000, 0x0000, 0xc0,0x00, 0x00,0x00,0x00,0x00,0x00,0x46);

BOOL WINAPI CreatePipe(PHANDLE read, PHANDLE write, LPSECURITY_ATTRIBUTES sa, DWORD size)
{
   return FALSE;
}

BOOL WINAPI CreateProcessW(LPCWSTR app, LPWSTR cmd, LPSECURITY_ATTRIBUTES psa, LPSECURITY_ATTRIBUTES tsa,
                           BOOL inherit, DWORD flags, LPVOID env, LPCWSTR cwd, LPSTARTUPINFOW si, LPPROCESS_INFORMATION pi)
{
   return FALSE;
}

HANDLE WINAPI CreateThread(LPSECURITY_ATTRIBUTES sa, SIZE_T stack, LPTHREAD_START_ROUTINE start,
                           LPVOID param, DWORD flags, LPDWORD tid)
{
   return NULL;
}

BOOL WINAPI EnumThreadWindows(DWORD tid, WNDENUMPROC fn, LPARAM lparam)
{
   return FALSE;
}

DWORD WINAPI ExpandEnvironmentStringsW(LPCWSTR src, LPWSTR dst, DWORD count)
{
   return 0;
}

UINT WINAPI GetCurrentDirectoryW(UINT len, LPWSTR buf)
{
   return 0;
}

BOOL WINAPI GetExitCodeProcess(HANDLE process, LPDWORD code)
{
   return FALSE;
}

BOOL WINAPI PostMessageW(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
   return FALSE;
}

BOOL WINAPI PostThreadMessageW(DWORD tid, UINT msg, WPARAM wp, LPARAM lp)
{
   return FALSE;
}

LSTATUS WINAPI RegGetValueW(HKEY hkey, LPCWSTR subkey, LPCWSTR value, DWORD flags,
                            LPDWORD type, PVOID data, LPDWORD len)
{
   return ERROR_FILE_NOT_FOUND;
}

BOOL WINAPI SHGetPathFromIDListW(LPCITEMIDLIST pidl, LPWSTR path)
{
   return FALSE;
}

HRESULT WINAPI SHGetSpecialFolderLocation(HWND hwnd, int csidl, LPITEMIDLIST *pidl)
{
   return E_FAIL;
}

BOOL WINAPI SetCurrentDirectoryW(LPCWSTR path)
{
   return FALSE;
}

BOOL WINAPI SetHandleInformation(HANDLE h, DWORD mask, DWORD flags)
{
   return FALSE;
}

BOOL WINAPI ShellExecuteExW(SHELLEXECUTEINFOW *info)
{
   return FALSE;
}

BOOL WINAPI TerminateProcess(HANDLE process, UINT code)
{
   return FALSE;
}

DWORD WINAPI WaitForSingleObject(HANDLE h, DWORD ms)
{
   return WAIT_FAILED;
}
