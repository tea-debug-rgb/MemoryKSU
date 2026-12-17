#include "elf_offset.h"
#include <algorithm>
#include <cstring>
#include <elf.h>
#include <map>

namespace memk::pattern {
namespace {
bool fail(std::string& error, const char* text) { error = text; return false; }
bool sameFile(const Region& a, const Region& b) {
    return a.path == b.path && a.inode == b.inode && a.deviceMajor == b.deviceMajor && a.deviceMinor == b.deviceMinor;
}
struct Load { uint64_t virtualPage, filePage, length; };
}
bool resolveElfOffset(const std::vector<Region>& maps, uint64_t address, std::string_view module,
                      uint64_t pageSize, const ElfReader& read, std::string& out, std::string& error,
                      const std::function<bool(std::string&)>& checkpoint) {
    if (module.empty() || module.find('\0') != std::string_view::npos) return fail(error, "module must be a nonempty path or basename");
    if (!pageSize || pageSize > (1u << 20)) return fail(error, "invalid system page size");
    RegionFilter filter; filter.module = module;
    const Region* owner = findRegion(maps, address);
    if (!owner || !matchesRegion(*owner, filter) || owner->path.empty() || owner->path.front() != '/' || !owner->inode)
        return fail(error, "address is not in the requested file module");
    for (const auto& region : maps) if (matchesRegion(region, filter) && region.path != owner->path)
        return fail(error, "ambiguous module basename; use full path");
    size_t work = 0;
    const auto tick = [&]() { return (++work % 256 != 0) || !checkpoint || checkpoint(error); };
    std::map<uint64_t, uint64_t> instances;  // load bias -> lowest loaded virtual page
    bool ownsAddress = false;
    for (const auto& header : maps) {
        if (!tick()) return false;
        if (header.fileOffset || !header.readable || !sameFile(header, *owner) || header.end - header.start < sizeof(Elf64_Ehdr)) continue;
        if (checkpoint && !checkpoint(error)) return false;
        Elf64_Ehdr elf{};
        if (!read(header.start, &elf, sizeof(elf), error)) return false;
        if (std::memcmp(elf.e_ident, ELFMAG, SELFMAG) || elf.e_ident[EI_CLASS] != ELFCLASS64 ||
            elf.e_ident[EI_DATA] != ELFDATA2LSB || elf.e_machine != EM_AARCH64 ||
            (elf.e_type != ET_DYN && elf.e_type != ET_EXEC) || elf.e_phentsize != sizeof(Elf64_Phdr) ||
            !elf.e_phnum || elf.e_phnum > 4096 || elf.e_phoff > (1u << 20)) continue;
        const size_t tableSize = elf.e_phnum * sizeof(Elf64_Phdr);
        if (tableSize > header.end - header.start || elf.e_phoff > header.end - header.start - tableSize) continue;
        std::vector<Elf64_Phdr> phdrs(elf.e_phnum);
        if (!read(header.start + elf.e_phoff, phdrs.data(), tableSize, error)) return false;
        std::vector<Load> loads;
        uint64_t minimumVaddr = UINT64_MAX;
        bool invalid = false, hasHeaderLoad = false;
        for (const auto& p : phdrs) if (p.p_type == PT_LOAD) {
            if (!tick()) return false;
            if (p.p_filesz > p.p_memsz || p.p_vaddr > UINT64_MAX - p.p_memsz ||
                p.p_offset > UINT64_MAX - p.p_filesz || p.p_offset % pageSize != p.p_vaddr % pageSize) { invalid = true; break; }
            const uint64_t virtualPage = p.p_vaddr - p.p_vaddr % pageSize;
            minimumVaddr = std::min(minimumVaddr, virtualPage);
            if (!p.p_filesz) continue;
            const uint64_t filePage = p.p_offset - p.p_offset % pageSize;
            const uint64_t last = p.p_vaddr + p.p_filesz;
            const uint64_t padding = last % pageSize ? pageSize - last % pageSize : 0;
            if (last > UINT64_MAX - padding) { invalid = true; break; }
            loads.push_back({virtualPage, filePage, last + padding - virtualPage});
            if (!p.p_offset && p.p_filesz >= sizeof(Elf64_Ehdr)) hasHeaderLoad = true;
        }
        if (invalid || !hasHeaderLoad || loads.empty()) continue;
        // A mapping with fileOffset==0 need not be the first PT_LOAD: a later
        // segment can have a nonzero p_offset rounded down to that same file page.
        // Infer every possible bias, then require *all* file-backed PT_LOAD pages
        // to agree with the current maps virtual-address/file-offset relationship.
        // Bionic load_bias = mapped segment start - page_start(p_vaddr):
        // https://android.googlesource.com/platform/bionic/+/refs/heads/main/linker/linker_phdr.cpp
        for (const auto& anchor : loads) {
            if (!tick()) return false;
            if (anchor.filePage || header.start < anchor.virtualPage) continue;
            const uint64_t bias = header.start - anchor.virtualPage;
            if (minimumVaddr > UINT64_MAX - bias) continue;
            const uint64_t base = bias + minimumVaddr;
            if (instances.count(bias)) continue;
            bool complete = true, containsOwner = false;
            for (const auto& load : loads) {
                if (!tick()) return false;
                if (load.virtualPage > UINT64_MAX - bias || load.length > UINT64_MAX - (bias + load.virtualPage)) { complete = false; break; }
                const uint64_t begin = bias + load.virtualPage, end = begin + load.length;
                for (uint64_t cursor = begin; cursor < end;) {
                    if (!tick()) return false;
                    const Region* region = findRegion(maps, cursor);
                    if (!region || !sameFile(*region, header) ||
                        region->fileOffset > UINT64_MAX - (cursor - region->start) ||
                        load.filePage > UINT64_MAX - (cursor - begin) ||
                        region->fileOffset + (cursor - region->start) != load.filePage + (cursor - begin)) {
                        complete = false; break;
                    }
                    const uint64_t next = std::min(end, region->end);
                    if (region == owner && address >= cursor && address < next) containsOwner = true;
                    cursor = next;
                }
                if (!complete) break;
            }
            if (complete) { instances.emplace(bias, base); ownsAddress = ownsAddress || containsOwner; }
        }
    }
    if (instances.empty()) return fail(error, "no complete mapped arm64 ELF load instance");
    if (instances.size() != 1) return fail(error, "module has multiple load instances");
    const uint64_t base = instances.begin()->second;
    if (!ownsAddress || address < base) return fail(error, "address mapping is not part of the module PT_LOAD image");
    out = hex(address - base);
    return !checkpoint || checkpoint(error);
}
}
