// SPDX-License-Identifier: GPL-2.0-only
// Windows. The driver package is installer/windows/driver: an INF that assigns the system WinUSB to the adapter, without .sys files of our own.
#include <algorithm>
#include <cwctype>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>

#include <winsock2.h>
#include <windows.h>
#include <wincrypt.h>
#include <iphlpapi.h>
#include <cfgmgr32.h>
#include <setupapi.h>
#include <newdev.h>

#include "setup.h"

namespace fs = std::filesystem;

namespace vrx::setup {
namespace {

constexpr const wchar_t *kInf = L"vrx-winusb.inf", *kCatalog = L"vrx-winusb.cat", *kCertificate = L"vrx-winusb.cer";
constexpr const wchar_t *kSigner = L"VRX RTL8812BU driver";  // dev.py driver sets the same name
constexpr const wchar_t *kStores[] = {L"Root", L"TrustedPublisher"};

std::wstring lower(std::wstring text) {
    std::ranges::transform(text, text.begin(), [](wchar_t c) { return static_cast<wchar_t>(std::towlower(c)); });
    return text;
}

fs::path own_folder() {
    std::wstring path(32768, L'\0');
    path.resize(GetModuleFileNameW(nullptr, path.data(), static_cast<DWORD>(path.size())));
    return fs::path(path).parent_path();
}

fs::path windows_folder() {
    wchar_t path[MAX_PATH] = L"";
    return {path, path + GetSystemWindowsDirectoryW(path, MAX_PATH)};
}

std::string bytes_of(const fs::path &path) {
    std::ifstream file(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(file), {}};
}

bool allowed() {
    HANDLE token = nullptr;
    TOKEN_ELEVATION elevation{};
    DWORD size = 0;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) return false;
    const bool good = GetTokenInformation(token, TokenElevation, &elevation, sizeof elevation, &size) && elevation.TokenIsElevated;
    CloseHandle(token);
    return good;
}

// --- connected adapters --------------------------------------------------------------------------

struct Devices {
    int count = 0, ready = 0;
    bool network = false;
};

std::wstring property(HDEVINFO set, SP_DEVINFO_DATA &device, DWORD what) {
    wchar_t text[2048] = L"";
    if (!SetupDiGetDeviceRegistryPropertyW(set, &device, what, nullptr, reinterpret_cast<BYTE *>(text), sizeof text - 2 * sizeof(wchar_t), nullptr)) return {};
    return text;  // the first line of the list is taken
}

// Whether the network goes through this adapter right now
bool network_up(HDEVINFO set, SP_DEVINFO_DATA &device) {
    const HKEY key = SetupDiOpenDevRegKey(set, &device, DICS_FLAG_GLOBAL, 0, DIREG_DRV, KEY_READ);
    if (key == INVALID_HANDLE_VALUE) return false;
    wchar_t id[64] = L"";
    DWORD size = sizeof id - sizeof(wchar_t);
    const bool found = RegQueryValueExW(key, L"NetCfgInstanceId", nullptr, nullptr, reinterpret_cast<BYTE *>(id), &size) == ERROR_SUCCESS;
    RegCloseKey(key);
    if (!found) return false;
    ULONG bytes = 64 * 1024;
    std::string buffer;
    ULONG result = ERROR_BUFFER_OVERFLOW;
    for (int k = 0; k < 3 && result == ERROR_BUFFER_OVERFLOW; k++) {
        buffer.resize(bytes);
        result = GetAdaptersAddresses(AF_UNSPEC, GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_DNS_SERVER, nullptr,
                                      reinterpret_cast<IP_ADAPTER_ADDRESSES *>(buffer.data()), &bytes);
    }
    if (result != ERROR_SUCCESS) return false;
    const std::wstring wanted = lower(id);
    for (auto *a = reinterpret_cast<const IP_ADAPTER_ADDRESSES *>(buffer.data()); a; a = a->Next)
        if (a->OperStatus == IfOperStatusUp && lower({a->AdapterName, a->AdapterName + strlen(a->AdapterName)}) == wanted) return true;
    return false;
}

Devices devices() {
    Devices all;
    const HDEVINFO set = SetupDiGetClassDevsW(nullptr, L"USB", nullptr, DIGCF_PRESENT | DIGCF_ALLCLASSES);
    if (set == INVALID_HANDLE_VALUE) return all;
    SP_DEVINFO_DATA device{};
    device.cbSize = sizeof device;
    for (DWORD k = 0; SetupDiEnumDeviceInfo(set, k, &device); k++) {
        const std::wstring id = lower(property(set, device, SPDRP_HARDWAREID));  // usb\vid_2357&pid_0138&rev_0210
        const bool ours = std::ranges::any_of(kAdapters, [&](const UsbId &one) {
            wchar_t start[32];
            swprintf(start, std::size(start), L"usb\\vid_%04x&pid_%04x", one.vid, one.pid);
            return id.starts_with(start) && id.find(L"&mi_") == std::wstring::npos;
        });
        if (!ours) continue;
        all.count++;
        if (lower(property(set, device, SPDRP_SERVICE)) == L"winusb") all.ready++;
        else all.network |= network_up(set, device);
    }
    SetupDiDestroyDeviceInfoList(set);
    return all;
}

// --- driver package in the Windows store ---------------------------------------------------------

struct Package {
    fs::path inf;   // C:\Windows\INF\oem12.inf
    bool current;   // the same one that lies next to the program
};

std::vector<Package> packages() {
    std::vector<Package> all;
    std::error_code error;
    const fs::path folder = own_folder() / L"driver";
    const std::string inf = bytes_of(folder / kInf), catalog = bytes_of(folder / kCatalog);
    const std::string mark = "CatalogFile = vrx-winusb.cat";
    for (const auto &entry : fs::directory_iterator(windows_folder() / L"INF", error)) {
        const std::wstring name = lower(entry.path().filename().wstring());
        if (!name.starts_with(L"oem") || !name.ends_with(L".inf")) continue;
        const std::string text = bytes_of(entry.path());
        if (text.find(mark) == std::string::npos) continue;
        const fs::path stored = windows_folder() / L"System32" / L"CatRoot" / L"{F750E6C3-38EE-11D1-85E5-00C04FC295EE}" / entry.path().filename().replace_extension(L".cat");
        all.push_back({entry.path(), !inf.empty() && text == inf && bytes_of(stored) == catalog});
    }
    return all;
}

// newdev.dll only from the system folder: the program runs with administrator rights
template <class F>
F newdev(const char *name) {
    static const HMODULE library = LoadLibraryExW(L"newdev.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    return library ? reinterpret_cast<F>(reinterpret_cast<void *>(GetProcAddress(library, name))) : nullptr;
}

bool delete_package(const fs::path &inf, BOOL &restart) {
    const auto uninstall = newdev<BOOL(WINAPI *)(HWND, LPCWSTR, DWORD, PBOOL)>("DiUninstallDriverW");
    BOOL needs = FALSE;
    const bool good = uninstall && uninstall(nullptr, inf.c_str(), 0, &needs);
    say("setup: %ls %s, error %lu", inf.filename().c_str(), good ? "removed" : "not removed", good ? 0ul : GetLastError());
    restart |= needs;
    return good;
}

// --- package certificate -------------------------------------------------------------------------

struct Certificate {
    PCCERT_CONTEXT handle = nullptr;
    explicit Certificate(const std::string &bytes) : handle(CertCreateCertificateContext(X509_ASN_ENCODING, reinterpret_cast<const BYTE *>(bytes.data()), static_cast<DWORD>(bytes.size()))) {}
    ~Certificate() { if (handle) CertFreeCertificateContext(handle); }
    Certificate(const Certificate &) = delete;
    Certificate &operator=(const Certificate &) = delete;
};

HCERTSTORE open_store(const wchar_t *name) { return CertOpenStore(CERT_STORE_PROV_SYSTEM_W, 0, 0, CERT_SYSTEM_STORE_LOCAL_MACHINE, name); }

bool trust(PCCERT_CONTEXT certificate) {
    bool good = true;
    for (const wchar_t *name : kStores) {
        const HCERTSTORE store = open_store(name);
        const bool added = store && CertAddCertificateContextToStore(store, certificate, CERT_STORE_ADD_REPLACE_EXISTING, nullptr);
        say("setup: certificate in %ls: %s, error %lu", name, added ? "yes" : "no", added ? 0ul : GetLastError());
        good &= added;
        if (store) CertCloseStore(store, 0);
    }
    return good;
}

// Removes our certificates, except the one we keep
bool distrust(PCCERT_CONTEXT keep) {
    bool good = true;
    for (const wchar_t *name : kStores) {
        const HCERTSTORE store = open_store(name);
        if (!store) {
            good = false;
            continue;
        }
        std::vector<PCCERT_CONTEXT> old;
        for (PCCERT_CONTEXT c = nullptr; (c = CertEnumCertificatesInStore(store, c));) {
            wchar_t subject[128] = L"", issuer[128] = L"";
            CertGetNameStringW(c, CERT_NAME_SIMPLE_DISPLAY_TYPE, 0, nullptr, subject, 128);
            CertGetNameStringW(c, CERT_NAME_SIMPLE_DISPLAY_TYPE, CERT_NAME_ISSUER_FLAG, nullptr, issuer, 128);
            if (std::wstring_view(subject) != kSigner || std::wstring_view(issuer) != kSigner) continue;
            if (keep && CertCompareCertificate(X509_ASN_ENCODING, c->pCertInfo, keep->pCertInfo)) continue;
            old.push_back(CertDuplicateCertificateContext(c));
        }
        for (PCCERT_CONTEXT c : old) good &= CertDeleteCertificateFromStore(c) != FALSE;  // also frees c itself
        if (!old.empty()) say("setup: %zu certificates removed from %ls", old.size(), name);
        CertCloseStore(store, 0);
    }
    return good;
}

void look_again() {
    DEVINST root = 0;
    if (CM_Locate_DevNodeW(&root, nullptr, CM_LOCATE_DEVNODE_NORMAL) == CR_SUCCESS) CM_Reenumerate_DevNode(root, CM_REENUMERATE_SYNCHRONOUS);
}

}  // namespace

Result check() {
    const Devices all = devices();
    const auto stored = packages();
    say("setup: %d adapters, %d with WinUSB, network %s, driver package %s", all.count, all.ready, all.network ? "yes" : "no",
        stored.empty() ? "no" : stored.front().current ? "current" : "other");
    const bool ready = all.count ? all.ready == all.count : std::ranges::any_of(stored, &Package::current);
    return ready ? kDone : all.network ? kNeededNetwork : kNeeded;
}

Result install() {
    if (!allowed()) return kNoRights;
    const fs::path folder = own_folder() / L"driver", inf = folder / kInf;
    std::error_code error;
    if (!fs::exists(inf, error) || !fs::exists(folder / kCatalog, error)) {
        say("setup: no driver package near the program");
        return kFailed;
    }
    // A build with a purchased certificate has no .cer file: Windows trusts it anyway
    const Certificate certificate(bytes_of(folder / kCertificate));
    if (certificate.handle && !trust(certificate.handle)) return kFailed;

    BOOL restart = FALSE;
    for (const Package &old : packages())
        if (!old.current) delete_package(old.inf, restart);
    distrust(certificate.handle);

    const auto add = newdev<BOOL(WINAPI *)(HWND, LPCWSTR, DWORD, PBOOL)>("DiInstallDriverW");
    BOOL needs = FALSE;
    SetLastError(0);
    bool good = add && add(nullptr, inf.c_str(), 0, &needs);
    say("setup: driver package: %s, error 0x%08lx", good ? "added" : "not added", good ? 0ul : GetLastError());
    restart |= needs;
    // The package is already in the store, but Windows kept another driver for the connected adapter
    if (const Devices now = devices(); now.ready < now.count) {
        const auto update = newdev<BOOL(WINAPI *)(HWND, LPCWSTR, LPCWSTR, DWORD, PBOOL)>("UpdateDriverForPlugAndPlayDevicesW");
        for (const UsbId &one : kAdapters) {
            wchar_t id[32];
            swprintf(id, std::size(id), L"USB\\VID_%04X&PID_%04X", one.vid, one.pid);
            needs = FALSE;
            if (update && update(nullptr, id, inf.c_str(), INSTALLFLAG_FORCE, &needs)) say("setup: %ls switched to WinUSB", id);
            restart |= needs;
        }
    }
    const Devices now = devices();
    good = now.count ? now.ready == now.count : !packages().empty();
    if (now.count && !good && !packages().empty()) restart = TRUE;
    say("setup: %d of %d adapters ready, restart %s", now.ready, now.count, restart ? "yes" : "no");
    return restart ? kReplug : good ? kDone : kFailed;
}

Result remove() {
    if (!allowed()) return kNoRights;
    BOOL restart = FALSE;
    bool good = true;
    for (const Package &one : packages()) good &= delete_package(one.inf, restart);
    good &= distrust(nullptr);
    look_again();
    return !good ? kFailed : restart ? kReplug : kDone;
}

}  // namespace vrx::setup
