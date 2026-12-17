// Disposable device-only target. Run as adb Shell (never root); all test writes
// are confined to its own mapping. https://man7.org/linux/man-pages/man2/mmap.2.html
#include <sys/mman.h>
#include <unistd.h>
#include <cstdint>
#include <cstdio>
#include <cstring>
int main(int, char** argv) {
    if (getuid() != 2000 || std::strlen(argv[0]) < std::strlen("com.android.shell")) return 2;
    std::memset(argv[0], 0, std::strlen(argv[0])); std::strcpy(argv[0], "com.android.shell");
    constexpr size_t size = 131072;
    const size_t page = static_cast<size_t>(sysconf(_SC_PAGESIZE));
    auto* data = static_cast<unsigned char*>(mmap(nullptr, size + page, PROT_READ | PROT_WRITE,
        MAP_PRIVATE | MAP_ANONYMOUS, -1, 0));
    if (data == MAP_FAILED) return 3;
    std::memset(data, 'A', size);
    const unsigned char marker[] = {0xde,0xad,0xbe,0x12,0x34,0x56,0x78,0xe0,0,0};
    std::memcpy(data + 65534, marker, sizeof(marker));
    std::memcpy(data + 256, "M7WATCH!", 8);
    std::memcpy(data + 512, "M7PTRCHN", 8);
    const uint64_t pointer = reinterpret_cast<uintptr_t>(data + 768);
    std::memcpy(data + 520, &pointer, 8);
    auto* code = static_cast<uint32_t*>(mmap(nullptr, page, PROT_READ | PROT_WRITE,
        MAP_PRIVATE | MAP_ANONYMOUS, -1, 0));
    if (code == MAP_FAILED) return 5;
    code[0] = 0x14000001u;  // b immediate; never executed.
    code[1] = 0xd503201fu;  // nop; must remain exact in auto-mask.
    if (mprotect(code, page, PROT_READ | PROT_EXEC)) return 6;
    const uint64_t codeAddress = reinterpret_cast<uintptr_t>(code);
    std::memcpy(data + 528, &codeAddress, 8);
    const uint64_t pointer2 = reinterpret_cast<uintptr_t>(data + 1024);
    std::memcpy(data + 776, &pointer2, 8);
    const uint32_t integer = 123456; const float number = 1.25f;
    std::memcpy(data + 1040, &integer, 4); std::memcpy(data + 1044, &number, 4);
    if (mprotect(data + size, page, PROT_NONE)) return 4;
    std::printf("%d 0x%llx %zu\n", getpid(), static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(data)), size);
    std::fflush(stdout);
    char command;
    while (read(STDIN_FILENO, &command, 1) == 1) {
        if (command == 'q') return 0;
        if (command == 'c') {
            uint32_t current; std::memcpy(&current, data + 264, 4); ++current;
            std::memcpy(data + 264, &current, 4);
            std::puts("changed"); std::fflush(stdout);
        }
        if (command == 'v') {
            uint32_t current; std::memcpy(&current, data + 1040, 4);
            std::printf("%u\n", current); std::fflush(stdout);
        }
    }
}
