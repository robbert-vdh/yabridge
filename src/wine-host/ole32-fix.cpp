#include "ole32-fix.h"

#include <cstdint>
#include <cstring>
#include <iostream>

#include "use-linux-asio.h"

#include <windows.h>
#include <ole2.h>

#ifdef __x86_64__

using RevokeDragDropFn = HRESULT(WINAPI*)(HWND);
static RevokeDragDropFn original_revoke_drag_drop = nullptr;

static HRESULT WINAPI checked_revoke_drag_drop(HWND window) {
    DWORD process_id = 0;
    if (IsWindow(window) && GetWindowThreadProcessId(window, &process_id) &&
        process_id != GetCurrentProcessId()) {
        return DRAGDROP_E_INVALIDHWND;
    }

    return original_revoke_drag_drop(window);
}

void install_revoke_drag_drop_fix() noexcept {
    const HMODULE ole32 = GetModuleHandleA("ole32.dll");
    if (!ole32 || original_revoke_drag_drop) {
        return;
    }

    uint8_t* base = reinterpret_cast<uint8_t*>(ole32);
    const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
    const auto* nt =
        reinterpret_cast<const IMAGE_NT_HEADERS64*>(base + dos->e_lfanew);
    const auto& directory =
        nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_EXPORT];
    if (!directory.VirtualAddress) {
        return;
    }

    const auto* exports = reinterpret_cast<const IMAGE_EXPORT_DIRECTORY*>(
        base + directory.VirtualAddress);
    const auto* names =
        reinterpret_cast<const DWORD*>(base + exports->AddressOfNames);
    const auto* ordinals =
        reinterpret_cast<const WORD*>(base + exports->AddressOfNameOrdinals);
    auto* functions =
        reinterpret_cast<DWORD*>(base + exports->AddressOfFunctions);

    DWORD* entry = nullptr;
    for (DWORD i = 0; i < exports->NumberOfNames; i++) {
        if (strcmp(reinterpret_cast<const char*>(base + names[i]),
                   "RevokeDragDrop") == 0) {
            entry = &functions[ordinals[i]];
            break;
        }
    }
    if (!entry) {
        return;
    }

    // Export addresses are unsigned 32-bit offsets from the module's base, so
    // we need a small jump stub within 4 GB above ole32
    uint8_t* stub = nullptr;
    const uintptr_t start =
        (reinterpret_cast<uintptr_t>(base) + nt->OptionalHeader.SizeOfImage +
         0xffff) &
        ~static_cast<uintptr_t>(0xffff);
    for (uintptr_t offset = 0; offset < 0x70000000 && !stub;
         offset += 0x10000) {
        stub = static_cast<uint8_t*>(
            VirtualAlloc(reinterpret_cast<void*>(start + offset), 0x1000,
                         MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE));
    }
    if (!stub) {
        return;
    }

    // mov rax, <checked_revoke_drag_drop>; jmp rax
    const uint64_t target =
        reinterpret_cast<uint64_t>(&checked_revoke_drag_drop);
    stub[0] = 0x48;
    stub[1] = 0xb8;
    memcpy(stub + 2, &target, sizeof(target));
    stub[10] = 0xff;
    stub[11] = 0xe0;

    DWORD old_protect = 0;
    if (!VirtualProtect(stub, 0x1000, PAGE_EXECUTE_READ, &old_protect) ||
        !VirtualProtect(entry, sizeof(*entry), PAGE_READWRITE, &old_protect)) {
        VirtualFree(stub, 0, MEM_RELEASE);
        return;
    }

    original_revoke_drag_drop =
        reinterpret_cast<RevokeDragDropFn>(base + *entry);
    *entry = static_cast<DWORD>(stub - base);
    VirtualProtect(entry, sizeof(*entry), old_protect, &old_protect);

    std::cerr << "Installed RevokeDragDrop() cross-process check" << std::endl;
}

#else

void install_revoke_drag_drop_fix() noexcept {}

#endif
