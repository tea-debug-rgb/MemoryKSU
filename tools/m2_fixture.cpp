// M2 device-only helper. Launched by adb as Shell (uid 2000), never root.
// Holds known writable bytes; the Lua integration test modifies only this helper.
// mmap/mprotect: https://man7.org/linux/man-pages/man2/mmap.2.html
#include <sys/mman.h>
#include <unistd.h>
#include <cstdio>
#include <cstdint>
#include <cstring>
int main(int argc, char** argv) {
    (void)argc;
    if (getuid() != 2000 || std::strlen(argv[0]) < std::strlen("com.android.shell")) return 2;
    // Android permits argv[0] changes; uid must ALSO match packages.list in the daemon.
    std::memset(argv[0], 0, std::strlen(argv[0]));
    std::strcpy(argv[0], "com.android.shell");
    constexpr size_t size = 131072;
    const size_t page = static_cast<size_t>(sysconf(_SC_PAGESIZE));
    auto* data = static_cast<unsigned char*>(mmap(nullptr, size + page, PROT_READ | PROT_WRITE,
                                                 MAP_PRIVATE | MAP_ANONYMOUS, -1, 0));
    if (data == MAP_FAILED) return 3;
    std::memset(data, 'A', size);
    const unsigned char marker[] = {0xaa, 0xde, 0xca, 0xfe, 0xba, 0xbe, 0x11, 0x22};
    std::memcpy(data + 65534, marker, sizeof(marker));
    if (mprotect(data + size, page, PROT_NONE) != 0) return 4;
    std::printf("%d 0x%llx %zu\n", getpid(), static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(data)), size);
    std::fflush(stdout);
    char command;
    while (read(STDIN_FILENO, &command, 1) == 1) {
        if (command == 'q') return 0;
        if (command == 'n' || command == 'r') {
            std::strcpy(argv[0], command == 'n' ? "com.android.systemui" : "com.android.shell");
            std::puts("renamed");
            std::fflush(stdout);
            continue;
        }
        // Independent confirmation of the Lua write, from the target's own memory.
        std::printf("%02x%02x%02x%02x\n", data[32], data[33], data[34], data[35]);
        std::fflush(stdout);
    }
    return 0;
}
