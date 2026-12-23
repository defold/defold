// Copyright 2020-2026 The Defold Foundation
// Copyright 2014-2020 King
// Copyright 2009-2014 Ragnar Svensson, Christian Murray
// Licensed under the Defold License version 1.0 (the "License"); you may not use
// this file except in compliance with the License.
//
// You may obtain a copy of the License, together with FAQs at
// https://www.defold.com/license
//
// Unless required by applicable law or agreed to in writing, software distributed
// under the License is distributed on an "AS IS" BASIS, WITHOUT WARRANTIES OR
// CONDITIONS OF ANY KIND, either express or implied. See the License for the
// specific language governing permissions and limitations under the License.

#ifdef _WIN32
// The Windows SDK gates PROC_THREAD_ATTRIBUTE_JOB_LIST on Windows 10.
#if _WIN32_WINNT < 0x0A00
#undef WINVER
#undef _WIN32_WINNT
#define WINVER 0x0A00
#define _WIN32_WINNT 0x0A00
#endif
#include <dlib/dalloca.h>
#include <dlib/safe_windows.h>
#endif

#include "launcher.h"
#include "macos_events.h"
#include <assert.h>
#include <stdint.h>
#include <inttypes.h>
#include <stdlib.h>
#include <stdio.h>
#include <errno.h>
#include <string.h>
#ifndef _WIN32
#include <unistd.h>
#endif

#include <dlib/dlib.h>
#include <dlib/path.h>
#include <dlib/sys.h>
#include <dlib/dstrings.h>
#include <dlib/log.h>
#include <dlib/configfile.h>
#include <dlib/template.h>

#ifdef __MACH__
#include <mach-o/dyld.h>
#include <signal.h>
#include <sys/sysctl.h>
#endif

#ifdef __linux__
#include <langinfo.h>
#include <locale.h>
#include <signal.h>
#include <sys/auxv.h>
#include <sys/sysinfo.h>
#endif

// bootstrap.resourcespath must default to resourcespath of the installation
#define RESOURCES_PATH_KEY ("bootstrap.resourcespath")
#define LAUNCHER_PATH_KEY ("bootstrap.launcherpath")
#define MAX_ARGS_SIZE (10 * DMPATH_MAX_PATH)

#ifdef __linux__
// Checks whether libc can load all requested categories into a temporary locale.
// An empty name uses the environment's locale settings. When the mask includes
// LC_CTYPE, its encoding must support characters beyond ASCII because OpenJDK
// uses that encoding to convert between Java strings and Linux filenames.
static bool IsUsableLocale(int categories, const char* name)
{
    locale_t locale = newlocale(categories, name, 0);
    if (!locale)
    {
        return false;
    }

    const char* codeset = nl_langinfo_l(CODESET, locale);
    // These names all identify 7-bit ASCII. ANSI_X3.4-1968 is the historical
    // standard name reported by glibc's C locale. US-ASCII is the preferred
    // MIME charset name, and ASCII is the common short name.
    bool ascii = strcmp(codeset, "ANSI_X3.4-1968") == 0 ||
                 strcmp(codeset, "US-ASCII") == 0 ||
                 strcmp(codeset, "ASCII") == 0;
    freelocale(locale);
    return !(categories & LC_CTYPE_MASK) || !ascii;
}

// Returns the name of the environment variable to override for the JVM.
// Prefer LC_CTYPE to preserve the user's other locale settings. LC_ALL is
// needed when it already overrides LC_CTYPE or another category, such as
// LC_MESSAGES, would prevent OpenJDK from loading the locale.
static const char* GetFallbackLocaleVariable()
{
    const char* lc_all = getenv("LC_ALL");
    if (lc_all != NULL && lc_all[0] != '\0')
    {
        return "LC_ALL";
    }

    const int categories_except_ctype = LC_ALL_MASK & ~LC_CTYPE_MASK;
    if (IsUsableLocale(categories_except_ctype, ""))
    {
        return "LC_CTYPE";
    }

    return "LC_ALL";
}

static bool TrySetLocaleVariable(const char* variable, const char* locale_name)
{
    // setenv accepts any string. Only the categories this variable overrides need to be installed.
    const int category_mask = strcmp(variable, "LC_CTYPE") == 0 ? LC_CTYPE_MASK : LC_ALL_MASK;
    return IsUsableLocale(category_mask, locale_name) && setenv(variable, locale_name, 1) == 0;
}

// Prepares the Linux editor JVM's environment for non-ASCII filenames.
// If the inherited locale is invalid or ASCII-only, try C.UTF-8 followed by
// en_US.UTF-8. Set LC_CTYPE when possible to preserve other locale settings,
// or LC_ALL when necessary. If both attempts fail, warn and continue startup.
static void ConfigureJavaFilenameLocale()
{
    // OpenJDK loads all locale categories before reading the filename encoding.
    if (IsUsableLocale(LC_ALL_MASK, ""))
    {
        return;
    }

    const char* variable = GetFallbackLocaleVariable();
    if (TrySetLocaleVariable(variable, "C.UTF-8"))
    {
        return;
    }

    // Some systems have the US English UTF-8 locale installed even when C.UTF-8 is unavailable.
    if (TrySetLocaleVariable(variable, "en_US.UTF-8"))
    {
        return;
    }

    dmLogWarning("Failed to configure a UTF-8 locale for editor filenames. Select an installed UTF-8 locale or install 'C.UTF-8'.");
}

#endif

// setenv does not exist in Windows. Make a wrapper for putenv for consistent API.
#ifdef _WIN32
static int setenv(const char *name, const char *value, int overwrite)
{
  int result = SetEnvironmentVariableA(name, value);
  if(result != 0) {
    return 0;
  }
  else {
    return -1;
  }
}
#endif

// We want to set the Xmx parameter of the JVM to 75% of the system physical
// memory to support large projects. Default is 25%. This parameter has to be
// set at start so we need to find out the amount of memory here in the
// launcher.
static uint64_t GetTotalRAM() {
  uint64_t value = 0;
#if defined(__MACH__)
  int mib [] = { CTL_HW, HW_MEMSIZE };
  size_t length = sizeof(value);
  sysctl(mib, 2, &value, &length, NULL, 0);
#elif defined(_WIN32)
  MEMORYSTATUSEX memstat;
  memstat.dwLength = sizeof(MEMORYSTATUSEX);
  GlobalMemoryStatusEx(&memstat);
  value = memstat.ullTotalPhys;
#elif defined(__linux__)
  struct sysinfo sinfo;
  sysinfo(&sinfo);
  value = sinfo.totalram;
#endif
  return value;
}

static void GetThreeQuartersRAMStr(char* buf, uint32_t buf_size, uint64_t cap) {
#if defined(__linux__)
  const char* fmt = "-Xmx%lu";
#else
  const char* fmt = "-Xmx%llu";
#endif
  uint64_t d_cap = (double)cap;
  double d_total_ram = (double)GetTotalRAM();
  double d_seventyfive_percent_ram = 0.75 * d_total_ram;
  if(d_seventyfive_percent_ram > d_cap) {
    d_seventyfive_percent_ram = d_cap;
  }
  snprintf(buf, buf_size, fmt, (uint64_t)d_seventyfive_percent_ram);
}

struct ReplaceContext
{
    dmConfigFile::HConfig m_Config;
    // Will be set to either bootstrap.resourcespath (if set) or the default installation resources path
    const char* m_ResourcesPath;
    const char* m_LauncherPath;
};

static const char* ReplaceCallback(void* user_data, const char* key)
{
    ReplaceContext* context = (ReplaceContext*)user_data;

    if (dmStrCaseCmp(key, RESOURCES_PATH_KEY) == 0)
    {
        return context->m_ResourcesPath;
    } else if (dmStrCaseCmp(key, LAUNCHER_PATH_KEY) == 0)
    {
        return context->m_LauncherPath;
    }

    return dmConfigFile::GetString(context->m_Config, key, 0x0);
}

static bool ConfigGetString(ReplaceContext* context, const char* key, char* buf, uint32_t buf_len)
{
    const char* value = dmConfigFile::GetString(context->m_Config, key, 0x0);
    if (value != 0x0)
    {
        dmTemplate::Result result = dmTemplate::RESULT_OK;
        char last_buf[MAX_ARGS_SIZE];
        *last_buf = '\0';
        dmStrlCpy(buf, value, buf_len);
        int tries_left = 5;
        while (result == dmTemplate::RESULT_OK && dmStrCaseCmp(buf, last_buf) != 0 && tries_left > 0)
        {
            dmStrlCpy(last_buf, buf, buf_len);
            result = dmTemplate::Format(context, buf, buf_len, last_buf, ReplaceCallback);
            --tries_left;
        }
        switch (result)
        {
        case dmTemplate::RESULT_OK:
            return true;
        case dmTemplate::RESULT_MISSING_REPLACEMENT:
            dmLogFatal("One of the replacements in %s could not be resolved: %s", key, buf);
            break;
        case dmTemplate::RESULT_BUFFER_TOO_SMALL:
            dmLogFatal("The buffer is too small to account for the replacements in %s.", key);
            break;
        case dmTemplate::RESULT_SYNTAX_ERROR:
            dmLogFatal("The value at %s has syntax errors: %s", key, buf);
            break;
        }
    }
    dmStrlCpy(buf, "", buf_len);
    return false;
}

#if defined(DM_LAUNCHER_CONSOLE)
static BOOL WINAPI ConsoleControlHandler(DWORD ctrl_type)
{
    bool keep_waiting_for_editor = ctrl_type == CTRL_C_EVENT || ctrl_type == CTRL_BREAK_EVENT;
    return keep_waiting_for_editor;
}
#endif

int Launch(int argc, char **argv) {
    char default_resources_path[DMPATH_MAX_PATH];
    char config_path[DMPATH_MAX_PATH];
    char java_path[DMPATH_MAX_PATH];
    char jar_path[DMPATH_MAX_PATH];
    char os_args[MAX_ARGS_SIZE];
    char vm_args[MAX_ARGS_SIZE];

    #if !defined(_WIN32)
    // New editor instances can start in a different working directory.
    char absolute_launcher_path[DMPATH_MAX_PATH];
    const char* launcher_path = argv[0];
    // A bare argv[0] was found through PATH, so use the path passed to the OS.
    #if defined(__MACH__)
    char executable_launcher_path[DMPATH_MAX_PATH];
    if (strchr(launcher_path, '/') == 0) {
        uint32_t path_size = sizeof(executable_launcher_path);
        if (_NSGetExecutablePath(executable_launcher_path, &path_size) != 0) {
            dmLogFatal("Failed to resolve launcher path: executable path is too long");
            return 5;
        }
        launcher_path = executable_launcher_path;
    }
    #elif defined(__linux__)
    if (strchr(launcher_path, '/') == 0) {
        launcher_path = (const char*)getauxval(AT_EXECFN);
        if (!launcher_path) {
            dmLogFatal("Failed to resolve launcher path: %s", strerror(errno));
            return 5;
        }
    }
    #endif
    if (launcher_path[0] != '/') {
        if (!getcwd(absolute_launcher_path, sizeof(absolute_launcher_path))) {
            dmLogFatal("Failed to resolve launcher path: %s", strerror(errno));
            return 5;
        }
        dmPath::Concat(absolute_launcher_path, launcher_path, absolute_launcher_path, sizeof(absolute_launcher_path));
        launcher_path = absolute_launcher_path;
    }
    #endif

    #if defined(__MACH__)
    // Make the dock happy. The application is probably identified from its executable. Without CFProcessPath
    // set autoupdate resulted in two dock icons, launching from command-line in two dock icons, etc
    setenv("CFProcessPath", launcher_path, 1);
    #endif

    #if defined(__linux__)
    // Linux resources are beside the executable, including when found via PATH.
    dmPath::Dirname(launcher_path, default_resources_path, sizeof(default_resources_path));
    #else
    dmSys::Result r = dmSys::GetResourcesPath(argc, (char**) argv, default_resources_path, sizeof(default_resources_path));
    if (r != dmSys::RESULT_OK) {
        dmLogFatal("Failed to locate resources path (%d)", r);
        return 5;
    }
    #endif

    dmStrlCpy(config_path, default_resources_path, sizeof(config_path));
    dmStrlCat(config_path, "/config", sizeof(config_path));

    dmConfigFile::HConfig config;
    dmConfigFile::Result cr = dmConfigFile::Load(config_path, argc, (const char**) argv, &config);

    if (cr != dmConfigFile::RESULT_OK) {
        dmLogFatal("Failed to load config file '%s' (%d)", config_path, cr);
        return 5;
    }

    if (dmConfigFile::GetInt(config, "launcher.debug", 0)) {
        dmLogSetLevel(LOG_SEVERITY_DEBUG);
    }

    ReplaceContext context;
    context.m_Config = config;
    context.m_ResourcesPath = dmConfigFile::GetString(config, RESOURCES_PATH_KEY, default_resources_path);
#if defined(_WIN32)
    char argv_0[DMPATH_MAX_PATH];
    GetModuleFileNameA(NULL, argv_0, DMPATH_MAX_PATH);
    context.m_LauncherPath = argv_0;
#else
    context.m_LauncherPath = launcher_path;
#endif
    if (*context.m_ResourcesPath == '\0')
    {
        context.m_ResourcesPath = default_resources_path;
    }

    const char* main = dmConfigFile::GetString(config, "launcher.main", "Main");

    ConfigGetString(&context, "launcher.java", java_path, sizeof(java_path));
    ConfigGetString(&context, "launcher.jar", jar_path, sizeof(jar_path));

    int max_args = 128;
    const char ** args = (const char**) new char*[max_args];
    int i = 0;
    args[i++] = java_path;
    args[i++] = "-cp";
    args[i++] = jar_path;

    const char* os_key = "";
#if defined(__MACH__)
    os_key = "platform.osx";
#elif defined(_WIN32)
    os_key = "platform.windows";
#elif defined(__linux__)
    os_key = "platform.linux";
#endif
    ConfigGetString(&context, os_key, os_args, sizeof(os_args));
    char* s, *last;
    s = dmStrTok(os_args, ",", &last);
    while (s) {
        args[i++] = s;
        s = dmStrTok(0, ",", &last);
    }

    ConfigGetString(&context, "launcher.vmargs", vm_args, sizeof(vm_args));
    s = dmStrTok(vm_args, ",", &last);
    while (s) {
        args[i++] = s;
        s = dmStrTok(0, ",", &last);
    }

    char ram_str_buf[100];
    GetThreeQuartersRAMStr(ram_str_buf, sizeof(ram_str_buf), 34359738368ull); // Max 32 gigs.
    args[i++] = ram_str_buf;

    args[i++] = (char*) main;
#if defined(__MACH__)
    bool headless = false;
    for (int j = 1; j < argc && strcmp(argv[j], "--") != 0; ++j) {
        if (strcmp(argv[j], "--headless") == 0) {
            headless = true;
            break;
        }
    }
    char** fileList = headless ? NULL : ReceiveFileOpenEvent();
    if(fileList) {
      char** p = fileList;
      while(*p && i < max_args - 1) {
        args[i++] = *p;
        p++;
      }
    }
#endif
    // Assumption that any command line option that does not start with --config
    // is a command line argument that we should pass on.
    for(int j = 1; j < argc && i < max_args; ++j) {
      if(strncmp("--config=", argv[j], sizeof("--config=")-1) != 0) {
        args[i++] = argv[j];
      }
    }
    args[i++] = 0;

    for (int j = 0; j < i; j++) {
        dmLogDebug("arg %d: %s", j, args[j]);
    }

    // Explicitly set the java environment variables so that our JVM does not
    // read some strange value configured in the system.
    setenv("_JAVA_OPTIONS", "", 1);
    setenv("JAVA_TOOL_OPTIONS", "", 1);

#ifdef _WIN32
    STARTUPINFOEXA startup;
    STARTUPINFOA& si = startup.StartupInfo;
    PROCESS_INFORMATION pi;
    int buffer_size = 32000;
    char* buffer = new char[buffer_size];

    QuoteArgv(args, buffer);

    dmLogDebug("%s", buffer);

    memset(&startup, 0, sizeof(startup));
    memset(&pi, 0, sizeof(pi));

    si.cb = sizeof(si);
    si.hStdOutput = GetStdHandle(STD_OUTPUT_HANDLE);
    si.hStdError = GetStdHandle(STD_ERROR_HANDLE);
    si.dwFlags |= STARTF_USESTDHANDLES;

#if defined(DM_LAUNCHER_CONSOLE)
    si.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
    DWORD creation_flags = 0;
    SetConsoleCtrlHandler(ConsoleControlHandler, TRUE);
#else
    DWORD creation_flags = CREATE_NO_WINDOW;
#endif

    // Bind the JVM process to a job object so Windows terminates it if the
    // launcher is killed (e.g. taskkill /F or Task Manager). Allow silent
    // breakaway for grandchildren so editor restart/update can spawn a new
    // launcher that outlives this one.
    HANDLE job = CreateJobObjectA(NULL, NULL);
    if (job != NULL) {
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION job_info;
        memset(&job_info, 0, sizeof(job_info));
        job_info.BasicLimitInformation.LimitFlags =
            JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE | JOB_OBJECT_LIMIT_SILENT_BREAKAWAY_OK;
        if (!SetInformationJobObject(job, JobObjectExtendedLimitInformation, &job_info, sizeof(job_info))) {
            dmLogWarning("Failed to configure job object (%lu). Java may outlive the launcher.", GetLastError());
            CloseHandle(job);
            job = NULL;
        }
    } else {
        dmLogWarning("Failed to create job object (%lu). Java may outlive the launcher.", GetLastError());
    }

    if (job != NULL)
    {
        // Assign Java to the job at creation so it cannot be orphaned during startup.
        SIZE_T size = 0;
        InitializeProcThreadAttributeList(NULL, 1, 0, &size);
        LPPROC_THREAD_ATTRIBUTE_LIST attributes = size ? (LPPROC_THREAD_ATTRIBUTE_LIST)dmAlloca(size) : NULL;
        if (!attributes || !InitializeProcThreadAttributeList(attributes, 1, 0, &size))
        {
            dmLogWarning("Failed to initialize process attributes (%lu). Java may outlive the launcher.", GetLastError());
        }
        else if (!UpdateProcThreadAttribute(attributes, 0, PROC_THREAD_ATTRIBUTE_JOB_LIST, &job, sizeof(job), NULL, NULL))
        {
            dmLogWarning("Failed to set the job list (%lu). Java may outlive the launcher.", GetLastError());
            DeleteProcThreadAttributeList(attributes);
        }
        else
        {
            startup.lpAttributeList = attributes;
            si.cb = sizeof(startup);
            creation_flags |= EXTENDED_STARTUPINFO_PRESENT;
        }
    }

    BOOL ret = CreateProcessA(0, buffer, 0, 0, TRUE, creation_flags, 0, 0, &si, &pi);
    DWORD err = ret ? ERROR_SUCCESS : GetLastError();
    if (startup.lpAttributeList)
    {
        DeleteProcThreadAttributeList(startup.lpAttributeList);

        // A restrictive parent job or older Windows version may reject the job list.
        if (err == ERROR_ACCESS_DENIED || err == ERROR_NOT_SUPPORTED || err == ERROR_INVALID_PARAMETER)
        {
            dmLogWarning("Failed to launch Java in the job (%lu). Retrying without it. Java may outlive the launcher.", err);
            si.cb = sizeof(si);
            creation_flags &= ~EXTENDED_STARTUPINFO_PRESENT;
            QuoteArgv(args, buffer);
            ret = CreateProcessA(0, buffer, 0, 0, TRUE, creation_flags, 0, 0, &si, &pi);
            err = ret ? ERROR_SUCCESS : GetLastError();
        }
    }

    if (!ret) {
        char* msg = NULL;
        if (job != NULL) {
            CloseHandle(job);
        }

        FormatMessageA(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS, 0, err, LANG_NEUTRAL, (LPSTR) &msg, 0, 0);
        dmLogFatal("Failed to launch application: %s (%lu)", msg ? msg : "Windows error", err);
        LocalFree((HLOCAL) msg);
        exit(5);
    }

    WaitForSingleObject( pi.hProcess, INFINITE);

    DWORD exit_code = 0;
    GetExitCodeProcess(pi.hProcess, &exit_code);

    CloseHandle( pi.hProcess  );
    CloseHandle( pi.hThread  );
    if (job != NULL) {
        CloseHandle(job);
    }

    delete[] buffer;
    delete[] args;
    dmConfigFile::Delete(config);

    return exit_code;
#else
    // Replace the launcher with the JVM so signals sent to the launcher PID
    // reach the editor, and on macOS so the launcher does not remain
    // registered with AppKit while blocking on the JVM. The editor starts a
    // new launcher when restarting.
    fflush(stdout);
    fflush(stderr);
    execv(args[0], (char *const *) args);

    char buf[2048];
    strerror_r(errno, buf, sizeof(buf));
    dmLogFatal("Failed to launch application: %s", buf);
#if defined(__MACH__)
    FreeFileList(fileList);
#endif
    delete[] args;
    dmConfigFile::Delete(config);
    return 127;
#endif
}

int main(int argc, char **argv) {
#if defined(__MACH__) || defined(__linux__)
    // The updater may close our output pipes while exiting. Failed startup
    // log writes must not terminate the launcher before it starts the JVM.
    signal(SIGPIPE, SIG_IGN);
#endif
#if defined(__linux__)
    ConfigureJavaFilenameLocale();
#endif
    dmLogInfo("Launcher version %s", DEFOLD_SHA1);
    return Launch(argc, argv);
}

#undef RESOURCES_PATH_KEY
#undef MAX_ARGS_SIZE
