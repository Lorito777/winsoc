#pragma once
#include <stdint.h>
#include <stdarg.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#define WINAPI
#define __stdcall
#define __declspec(x)
#define TRUE 1
#define FALSE 0
#define MAX_PATH 260
typedef void *HANDLE,*PVOID,*LPVOID; typedef uint32_t DWORD,ULONG,UINT; typedef int32_t LONG; typedef int BOOL; typedef uint8_t BYTE,BOOLEAN,*PBOOLEAN; typedef uint16_t WORD; typedef uint64_t ULONGLONG; typedef const wchar_t*LPCWSTR; typedef wchar_t*LPWSTR;
typedef union { long long QuadPart; } LARGE_INTEGER; typedef struct { DWORD a,b; } FILETIME;
typedef struct { WORD wYear,wMonth,wDay,wHour,wMinute,wSecond; } SYSTEMTIME; typedef struct { DWORD x; FILETIME ftLastWriteTime; } WIN32_FILE_ATTRIBUTE_DATA;
#define INVALID_HANDLE_VALUE ((HANDLE)(intptr_t)-1)
enum { GENERIC_READ=1,GENERIC_WRITE=2,FILE_SHARE_READ=1,FILE_SHARE_WRITE=2,FILE_SHARE_DELETE=4,CREATE_ALWAYS=2,OPEN_EXISTING=3,FILE_ATTRIBUTE_NORMAL=128,MEM_COMMIT=1,MEM_RESERVE=2,MEM_RELEASE=4,PAGE_READWRITE=4,GetFileExInfoStandard=0,ERROR_ALREADY_EXISTS=183,ABOVE_NORMAL_PRIORITY_CLASS=1 };
#define FILE_DEVICE_UNKNOWN 0x22
#define FILE_DEVICE_NETWORK 0x12
#define METHOD_BUFFERED 0
#define FILE_ANY_ACCESS 0
#define CTL_CODE(d,f,m,a) (((d)<<16)|((a)<<14)|((f)<<2)|(m))
BOOL DeviceIoControl(HANDLE,DWORD,LPVOID,DWORD,LPVOID,DWORD,DWORD*,void*);
static uint32_t gReloj; static inline BOOL QueryPerformanceCounter(LARGE_INTEGER*l){l->QuadPart=++gReloj;return 1;} static inline BOOL QueryPerformanceFrequency(LARGE_INTEGER*l){l->QuadPart=1000;return 1;}
static inline void Sleep(DWORD m){gReloj+=m;} static inline HANDLE CreateFileA(const char*a,DWORD b,DWORD c,void*d,DWORD e,DWORD f,HANDLE g){return INVALID_HANDLE_VALUE;}
static inline BOOL WriteFile(HANDLE h,const void*b,DWORD n,DWORD*w,void*o){volatile uint8_t s=0;for(DWORD i=0;i<n;i++)s+=((const uint8_t*)b)[i];*w=n;return 1;} static inline BOOL ReadFile(HANDLE h,void*b,DWORD n,DWORD*r,void*o){*r=0;return 0;}
static inline BOOL CloseHandle(HANDLE h){return 1;} static inline BOOL DeleteFileA(const char*f){return 0;} static inline DWORD GetFileSize(HANDLE h,void*p){return 0;} static inline BOOL GetFileAttributesExA(const char*a,int b,void*c){return 0;}
static inline void*VirtualAlloc(void*a,size_t n,DWORD t,DWORD p){return calloc(1,n);} static inline BOOL VirtualFree(void*p,size_t n,DWORD t){free(p);return 1;}
static inline void GetLocalTime(SYSTEMTIME*t){t->wDay=t->wMonth=1;t->wHour=t->wMinute=t->wSecond=59;}
static inline int wvsprintfA(char*b,const char*f,va_list a){return vsnprintf(b,1024,f,a)>1023?1023:(int)0+__builtin_strlen(b);} static inline int wsprintfA(char*b,const char*f,...){va_list a;va_start(a,f);int n=wvsprintfA(b,f,a);va_end(a);return n;}
static inline char*lstrcpyA(char*d,const char*s){return __builtin_strcpy(d,s);} static inline char*lstrcpynA(char*d,const char*s,int n){int i=0;for(;i<n-1&&s[i];i++)d[i]=s[i];d[i]=0;return d;} static inline int lstrcmpA(const char*a,const char*b){return __builtin_strcmp(a,b);}
static inline void SetConsoleTextAttribute(HANDLE h,WORD c){} 
#define SecureZeroMemory(p,n) memset(p,0,n)
#define LocalFree free
static inline HANDLE CreateMutexA(void*a,BOOL b,const char*c){return 0;} static inline DWORD GetLastError(void){return 0;} static inline void ExitProcess(UINT c){exit(c);} static inline BOOL CreateDirectoryA(const char*a,void*b){return 1;} static inline HANDLE GetCurrentProcess(void){return 0;} static inline BOOL SetPriorityClass(HANDLE h,DWORD c){return 1;}
