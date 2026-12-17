// Release key tool, used on the developer's PC only.
//   signer genkey <private key file> <header for the app>   makes a new ECDSA P-256 key pair
//   signer sign <private key file> <file> <signature file>   signs a file (SHA-256)
#include <windows.h>
#include <bcrypt.h>
#include <cstdio>
#include <string>
#include <vector>
#pragma comment(lib, "bcrypt.lib")

static std::vector<unsigned char> ReadAll(const wchar_t* path) {
    std::vector<unsigned char> d;
    FILE* f = _wfopen(path, L"rb");
    if (!f) return d;
    fseek(f, 0, SEEK_END);
    d.resize(ftell(f));
    fseek(f, 0, SEEK_SET);
    fread(d.data(), 1, d.size(), f);
    fclose(f);
    return d;
}
static bool WriteAll(const wchar_t* path, const void* p, size_t n) {
    FILE* f = _wfopen(path, L"wb");
    if (!f) return false;
    bool ok = fwrite(p, 1, n, f) == n;
    fclose(f);
    return ok;
}

int wmain(int argc, wchar_t** argv) {
    if (argc == 4 && !wcscmp(argv[1], L"genkey")) {
        if (GetFileAttributesW(argv[2]) != INVALID_FILE_ATTRIBUTES) { fwprintf(stderr, L"%s exists already; not replacing a release key\n", argv[2]); return 1; }
        BCRYPT_KEY_HANDLE k = nullptr;
        BCryptGenerateKeyPair(BCRYPT_ECDSA_P256_ALG_HANDLE, &k, 256, 0);
        BCryptFinalizeKeyPair(k, 0);
        ULONG n = 0;
        BCryptExportKey(k, nullptr, BCRYPT_ECCPRIVATE_BLOB, nullptr, 0, &n, 0);
        std::vector<unsigned char> priv(n);
        BCryptExportKey(k, nullptr, BCRYPT_ECCPRIVATE_BLOB, priv.data(), n, &n, 0);
        BCryptExportKey(k, nullptr, BCRYPT_ECCPUBLIC_BLOB, nullptr, 0, &n, 0);
        std::vector<unsigned char> pub(n);
        BCryptExportKey(k, nullptr, BCRYPT_ECCPUBLIC_BLOB, pub.data(), n, &n, 0);
        BCryptDestroyKey(k);
        if (!WriteAll(argv[2], priv.data(), priv.size())) return 1;
        std::string h = "// Public half of the Hypercast release key. Updates must carry its signature.\n// Made by tools/signer.exe genkey; the private half stays on the release PC.\nstatic const unsigned char UPDATE_PUBLIC_KEY[] = {";
        for (size_t i = 0; i < pub.size(); i++) { char b[8]; sprintf_s(b, "%s0x%02x", i ? ", " : "", pub[i]); h += b; }
        h += "};\n";
        return WriteAll(argv[3], h.data(), h.size()) ? 0 : 1;
    }
    if (argc == 5 && !wcscmp(argv[1], L"sign")) {
        auto priv = ReadAll(argv[2]), data = ReadAll(argv[3]);
        if (priv.empty() || data.empty()) { fwprintf(stderr, L"cannot read key or file\n"); return 1; }
        unsigned char hash[32], sig[64];
        BCryptHash(BCRYPT_SHA256_ALG_HANDLE, nullptr, 0, data.data(), (ULONG)data.size(), hash, 32);
        BCRYPT_KEY_HANDLE k = nullptr;
        ULONG n = 0;
        if (!BCRYPT_SUCCESS(BCryptImportKeyPair(BCRYPT_ECDSA_P256_ALG_HANDLE, nullptr, BCRYPT_ECCPRIVATE_BLOB, &k, priv.data(), (ULONG)priv.size(), 0)) ||
            !BCRYPT_SUCCESS(BCryptSignHash(k, nullptr, hash, 32, sig, 64, &n, 0)) || n != 64) { fwprintf(stderr, L"signing failed\n"); return 1; }
        BCryptDestroyKey(k);
        return WriteAll(argv[4], sig, 64) ? 0 : 1;
    }
    fwprintf(stderr, L"usage: signer genkey <key> <header> | signer sign <key> <file> <sig>\n");
    return 2;
}
