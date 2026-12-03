// PatchSet: verified, atomic installation of byte patches into the game's .text with rollback.
#pragma once
#include <cstdint>
#include <string>
#include <vector>

namespace patch {

struct Patch {
    std::string name;
    uintptr_t addr = 0;
    std::vector<uint8_t> expect;   // bytes that must be present at addr (superset of the bytes replaced)
    size_t offset = 0;             // where inside `expect` the replacement starts
    std::vector<uint8_t> repl;     // replacement bytes
    std::vector<uint8_t> saved;    // original bytes (filled on apply)
    bool applied = false;
};

class PatchSet {
public:
    // Adds a patch. `expect` is the signature (must match at addr), `repl` is written at addr+offset.
    void Add(std::string name, uintptr_t addr, std::vector<uint8_t> expect, size_t offset, std::vector<uint8_t> repl);
    // Replaces a 4-byte absolute operand at addr+operandOffset with `newTarget`.
    void AddOperand(std::string name, uintptr_t addr, std::vector<uint8_t> expect, size_t operandOffset,
                    const void* newTarget);
    // Redirects a rel32 call/jmp at addr (opcode E8/E9) to `target`.
    void AddRel32(std::string name, uintptr_t addr, std::vector<uint8_t> expect, const void* target);

    // Checks every patch; returns false and appends reasons if any signature does not match.
    bool Verify(std::vector<std::string>& errors) const;
    // Writes all patches or none. Returns false on failure (everything already written is reverted).
    bool Apply(std::string& error);
    void Revert();
    size_t Size() const { return patches_.size(); }
    const std::vector<Patch>& Items() const { return patches_; }

private:
    std::vector<Patch> patches_;
};

// Signature helpers
std::vector<uint8_t> Bytes(const char* hex);      // "E8 C9 86 65 00" -> bytes
bool Matches(uintptr_t addr, const std::vector<uint8_t>& sig);
// Finds all occurrences of `sig` in [begin, end). Used only for diagnostics when a signature moved.
std::vector<uintptr_t> FindAll(uintptr_t begin, uintptr_t end, const std::vector<uint8_t>& sig, size_t maxHits = 4);
bool WriteMemory(uintptr_t addr, const void* data, size_t len);

} // namespace patch
