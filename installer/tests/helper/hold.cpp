// spool_installer_hold <file>: maps a file as a host maps a plug-in's module, prints "held", and waits (two minutes at
// most) to be killed. The installer's loaded check must find it (installer/tests/installer_test.cpp). Windows loads
// the module without running any of its code (DONT_RESOLVE_DLL_REFERENCES); macOS maps it with mmap, which lsof lists.

#include <cstdio>

#ifdef _WIN32
 #ifndef WIN32_LEAN_AND_MEAN
  #define WIN32_LEAN_AND_MEAN
 #endif
 #include <windows.h>

int wmain(int argc, wchar_t** argv)
{
    if (argc < 2)
        return 2;
    const HMODULE module = LoadLibraryExW(argv[1], nullptr, DONT_RESOLVE_DLL_REFERENCES);
    std::puts(module != nullptr ? "held" : "failed");
    std::fflush(stdout);
    if (module == nullptr)
        return 1;
    Sleep(120000);
    return 0;
}
#else
 #include <fcntl.h>
 #include <sys/mman.h>
 #include <sys/stat.h>
 #include <unistd.h>

int main(int argc, char** argv)
{
    if (argc < 2)
        return 2;
    const int fd = open(argv[1], O_RDONLY);
    struct stat info = {};
    void* mapped = fd >= 0 && fstat(fd, &info) == 0 && info.st_size > 0
                       ? mmap(nullptr, static_cast<size_t>(info.st_size), PROT_READ, MAP_SHARED, fd, 0)
                       : MAP_FAILED;
    std::puts(mapped != MAP_FAILED ? "held" : "failed");
    std::fflush(stdout);
    if (mapped == MAP_FAILED)
        return 1;
    sleep(120);
    return 0;
}
#endif
