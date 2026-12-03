#include "patch.h"
#include <windows.h>
#include <cstdio>
#include <cstring>

namespace patch {

std::vector<uint8_t> Bytes(const char* hex) {
    std::vector<uint8_t> out;
    int hi = -1;
    for (const char* p = hex; *p; ++p) {
        int v;
        char c = *p;
        if (c >= '0' && c <= '9') v = c - '0';
        else if (c >= 'a' && c <= 'f') v = c - 'a' + 10;
        else if (c >= 'A' && c <= 'F') v = c - 'A' + 10;
        else continue;
        if (hi < 0) hi = v;
        else { out.push_back(uint8_t(hi << 4 | v)); hi = -1; }
    }
    return out;
}

static bool Readable(uintptr_t addr, size_t len) {
    MEMORY_BASIC_INFORMATION mbi;
    uintptr_t p = addr, end = addr + len;
    while (p < end) {
        if (!VirtualQuery(reinterpret_cast<void*>(p), &mbi, sizeof(mbi))) return false;
        if (mbi.State != MEM_COMMIT || (mbi.Protect & (PAGE_NOACCESS | PAGE_GUARD))) return false;
        p = reinterpret_cast<uintptr_t>(mbi.BaseAddress) + mbi.RegionSize;
    }
    return true;
}

bool Matches(uintptr_t addr, const std::vector<uint8_t>& sig) {
    if (!Readable(addr, sig.size())) return false;
    return memcmp(reinterpret_cast<const void*>(addr), sig.data(), sig.size()) == 0;
}

std::vector<uintptr_t> FindAll(uintptr_t begin, uintptr_t end, const std::vector<uint8_t>& sig, size_t maxHits) {
    std::vector<uintptr_t> hits;
    if (sig.empty() || !Readable(begin, end - begin)) return hits;
    const uint8_t* p = reinterpret_cast<const uint8_t*>(begin);
    const uint8_t* e = reinterpret_cast<const uint8_t*>(end) - sig.size();
    while (p <= e && hits.size() < maxHits) {
        p = static_cast<const uint8_t*>(memchr(p, sig[0], size_t(e - p) + 1));
        if (!p) break;
        if (memcmp(p, sig.data(), sig.size()) == 0) hits.push_back(reinterpret_cast<uintptr_t>(p));
        ++p;
    }
    return hits;
}

bool WriteMemory(uintptr_t addr, const void* data, size_t len) {
    DWORD old;
    if (!VirtualProtect(reinterpret_cast<void*>(addr), len, PAGE_EXECUTE_READWRITE, &old)) return false;
    memcpy(reinterpret_cast<void*>(addr), data, len);
    DWORD tmp;
    VirtualProtect(reinterpret_cast<void*>(addr), len, old, &tmp);
    FlushInstructionCache(GetCurrentProcess(), reinterpret_cast<void*>(addr), len);
    return true;
}

void PatchSet::Add(std::string name, uintptr_t addr, std::vector<uint8_t> expect, size_t offset,
                   std::vector<uint8_t> repl) {
    Patch p;
    p.name = std::move(name);
    p.addr = addr;
    p.expect = std::move(expect);
    p.offset = offset;
    p.repl = std::move(repl);
    patches_.push_back(std::move(p));
}

void PatchSet::AddOperand(std::string name, uintptr_t addr, std::vector<uint8_t> expect, size_t operandOffset,
                          const void* newTarget) {
    uint32_t t = uint32_t(reinterpret_cast<uintptr_t>(newTarget));
    std::vector<uint8_t> r(4);
    memcpy(r.data(), &t, 4);
    Add(std::move(name), addr, std::move(expect), operandOffset, std::move(r));
}

void PatchSet::AddRel32(std::string name, uintptr_t addr, std::vector<uint8_t> expect, const void* target) {
    int32_t rel = int32_t(reinterpret_cast<uintptr_t>(target) - (addr + 5));
    std::vector<uint8_t> r(4);
    memcpy(r.data(), &rel, 4);
    Add(std::move(name), addr, std::move(expect), 1, std::move(r));
}

bool PatchSet::Verify(std::vector<std::string>& errors) const {
    bool ok = true;
    for (const auto& p : patches_) {
        if (p.offset + p.repl.size() > p.expect.size()) {
            errors.push_back(p.name + ": internal error (replacement outside signature)");
            ok = false;
            continue;
        }
        if (!Matches(p.addr, p.expect)) {
            char buf[160];
            auto hits = FindAll(0x401000, 0xF82000, p.expect);
            std::string where;
            for (auto h : hits) { _snprintf_s(buf, sizeof(buf), _TRUNCATE, " 0x%X", unsigned(h)); where += buf; }
            _snprintf_s(buf, sizeof(buf), _TRUNCATE, "%s: signature mismatch at 0x%X (found elsewhere:%s)",
                        p.name.c_str(), unsigned(p.addr), where.empty() ? " none" : where.c_str());
            errors.push_back(buf);
            ok = false;
        }
    }
    // Overlap check: two patches must not write the same bytes.
    for (size_t i = 0; i < patches_.size(); ++i)
        for (size_t j = i + 1; j < patches_.size(); ++j) {
            uintptr_t a0 = patches_[i].addr + patches_[i].offset, a1 = a0 + patches_[i].repl.size();
            uintptr_t b0 = patches_[j].addr + patches_[j].offset, b1 = b0 + patches_[j].repl.size();
            if (a0 < b1 && b0 < a1) {
                errors.push_back(patches_[i].name + " overlaps " + patches_[j].name);
                ok = false;
            }
        }
    return ok;
}

bool PatchSet::Apply(std::string& error) {
    for (auto& p : patches_) {
        uintptr_t dst = p.addr + p.offset;
        p.saved.assign(reinterpret_cast<const uint8_t*>(dst), reinterpret_cast<const uint8_t*>(dst) + p.repl.size());
        if (!WriteMemory(dst, p.repl.data(), p.repl.size())) {
            error = p.name + ": VirtualProtect failed";
            Revert();
            return false;
        }
        p.applied = true;
    }
    return true;
}

void PatchSet::Revert() {
    for (auto it = patches_.rbegin(); it != patches_.rend(); ++it) {
        if (!it->applied) continue;
        WriteMemory(it->addr + it->offset, it->saved.data(), it->saved.size());
        it->applied = false;
    }
}

} // namespace patch
