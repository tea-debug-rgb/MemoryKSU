// Deterministic production-resolver tests: no process access or target writes.
#include "pattern/elf_offset.h"
#include <cassert>
#include <cstring>
#include <elf.h>
#include <iostream>

namespace {
constexpr uint64_t base = 0x100000;
memk::Region region(uint64_t start, uint64_t end, uint64_t offset) {
    memk::Region value;
    value.start = start; value.end = end; value.fileOffset = offset;
    value.readable = true; value.inode = 17; value.deviceMajor = 8; value.deviceMinor = 1;
    value.path = "/fixture/libedge.so";
    return value;
}
std::vector<unsigned char> image(uint64_t secondOffset, uint64_t secondVirtual, uint64_t secondSize) {
    std::vector<unsigned char> file(0x6000);
    Elf64_Ehdr header{};
    std::memcpy(header.e_ident, ELFMAG, SELFMAG);
    header.e_ident[EI_CLASS] = ELFCLASS64; header.e_ident[EI_DATA] = ELFDATA2LSB;
    header.e_type = ET_DYN; header.e_machine = EM_AARCH64;
    header.e_phoff = sizeof(header); header.e_phnum = 2; header.e_phentsize = sizeof(Elf64_Phdr);
    Elf64_Phdr loads[2]{};
    loads[0].p_type = PT_LOAD; loads[0].p_filesz = loads[0].p_memsz = 0x800;
    loads[1].p_type = PT_LOAD; loads[1].p_offset = secondOffset; loads[1].p_vaddr = secondVirtual;
    loads[1].p_filesz = loads[1].p_memsz = secondSize;
    std::memcpy(file.data(), &header, sizeof(header));
    std::memcpy(file.data() + sizeof(header), loads, sizeof(loads));
    return file;
}
bool resolve(const std::vector<memk::Region>& maps, const std::vector<unsigned char>& file,
             uint64_t address, std::string_view module, std::string& out, std::string& error) {
    return memk::pattern::resolveElfOffset(maps, address, module, 4096,
        [&](uint64_t cursor, void* data, size_t length, std::string& reason) {
            const auto* map = memk::findRegion(maps, cursor);
            if (!map || length > map->end - cursor) { reason = "synthetic read outside mapping"; return false; }
            const uint64_t offset = map->fileOffset + cursor - map->start;
            if (offset > file.size() || length > file.size() - offset) { reason = "synthetic read outside file"; return false; }
            std::memcpy(data, file.data() + offset, length); return true;
        }, out, error);
}
}
int main() {
    // Both maps have offset zero, but are different PT_LOAD pages in ONE image.
    // The later segment starts halfway into file page zero at virtual page one.
    auto file = image(0x800, 0x1800, 0x800);
    std::vector<memk::Region> maps{region(base, base + 0x1000, 0), region(base + 0x1000, base + 0x2000, 0)};
    std::string out, error;
    assert(resolve(maps, file, base + 0x1850, "libedge.so", out, error));
    assert(out == "0x1850");
    assert(resolve(maps, file, base + 0x50, "/fixture/libedge.so", out, error));
    assert(out == "0x50");

    // A separate nonzero-file-offset mmap of this path is not a module segment.
    maps.push_back(region(base + 0x10000, base + 0x11000, 0x1000));
    assert(!resolve(maps, file, base + 0x10100, "libedge.so", out, error));
    assert(error.find("not part") != std::string::npos);
    assert(resolve(maps, file, base + 0x1850, "libedge.so", out, error));
    assert(out == "0x1850");

    // A real second complete load bias remains ambiguous, unlike rounded offsets.
    maps.push_back(region(base + 0x20000, base + 0x21000, 0));
    maps.push_back(region(base + 0x21000, base + 0x22000, 0));
    assert(!resolve(maps, file, base + 0x1850, "libedge.so", out, error));
    assert(error.find("multiple load instances") != std::string::npos);

    // Unequal virtual/file offsets and a protection-split PT_LOAD must work.
    file = image(0x1000, 0x3000, 0x2000);
    maps = {region(base, base + 0x1000, 0), region(base + 0x3000, base + 0x4000, 0x1000),
            region(base + 0x4000, base + 0x5000, 0x2000)};
    maps[2].writable = true;
    assert(resolve(maps, file, base + 0x4100, "libedge.so", out, error));
    assert(out == "0x4100");
    maps[2].fileOffset = 0x3000;
    assert(!resolve(maps, file, base + 0x3100, "libedge.so", out, error));
    maps[2].fileOffset = 0x2000;
    maps[2].inode = 18;
    assert(!resolve(maps, file, base + 0x3100, "libedge.so", out, error));
    maps[2].inode = 17;
    auto other = region(base + 0x10000, base + 0x11000, 0);
    other.path = "/different/libedge.so"; maps.push_back(other);
    assert(!resolve(maps, file, base + 0x3100, "libedge.so", out, error));
    assert(error.find("ambiguous module basename") != std::string::npos);
    assert(resolve(maps, file, base + 0x3100, "/fixture/libedge.so", out, error));
    assert(out == "0x3100");
    std::cout << "PASS ELF rounded-offset aliases, unrelated mmap, load bias, split maps and ambiguity\n";
}
