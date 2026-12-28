#include <windows.h>
#include <appmodel.h>
#include <objbase.h>
#include <XGameRuntime.h>
#include <cstring>
#include <iostream>
#include <string>
#include <vector>

namespace xv::cli {
namespace {
bool ok(const char *api, HRESULT hr) {
    std::cout << api << " 0x" << std::hex << static_cast<unsigned long>(hr) << std::dec << std::endl;
    return SUCCEEDED(hr);
}

struct Match {
    const char *store;
    char identifier[XPACKAGE_IDENTIFIER_MAX_LENGTH + 1]{};
    unsigned count{};
};

bool CALLBACK visit(void *ctx, const XPackageDetails *p) {
    auto &m = *static_cast<Match *>(ctx);
    if (!p->installing && p->storeId && !_stricmp(m.store, p->storeId) && p->packageIdentifier) {
        ++m.count;
        strcpy_s(m.identifier, p->packageIdentifier);
    }
    return true;
}

struct Session {
    XStoreContextHandle context{};
    XPackageMountHandle mount{};
    ~Session() {
        if (mount) XPackageCloseMountHandle(mount);
        if (context) XStoreCloseContextHandle(context);
        XGameRuntimeUninitialize();
    }
};
}

// The file is evidence only. Only the OS can supply an installed package identifier.
int probe_store(const std::vector<std::uint8_t> &header, const char *store, const char *content) {
    const std::string guid(content);
    GUID id{};
    if (guid.size() != 36 || strlen(store) != 12 ||
        FAILED(CLSIDFromString((L"{" + std::wstring(guid.begin(), guid.end()) + L"}").c_str(), &id)) ||
        header.size() < 0x230 || memcmp(header.data() + 0x220, &id, sizeof id)) {
        std::cerr << "Invalid identifiers or XVD volume mismatch\n";
        return 2;
    }
    std::cout << "XVD volume matches " << content << " requested Store ID " << store << std::endl;
    wchar_t full_name[PACKAGE_FULL_NAME_MAX_LENGTH + 1]{};
    UINT32 length = PACKAGE_FULL_NAME_MAX_LENGTH + 1;
    const auto identity = GetCurrentPackageFullName(&length, full_name);
    std::cout << "GetCurrentPackageFullName: " << identity;
    if (identity == ERROR_SUCCESS)
        std::cout << " " << std::string(full_name, full_name + length - 1);
    std::cout << std::endl;
    if (!ok("XGameRuntimeInitialize", XGameRuntimeInitialize())) return 3;
    Session session;
    std::cout << "XPackageIsPackagedProcess: " << XPackageIsPackagedProcess() << std::endl;
    char current[XPACKAGE_IDENTIFIER_MAX_LENGTH + 1]{};
    const bool identified = ok("XPackageGetCurrentProcessPackageIdentifier",
        XPackageGetCurrentProcessPackageIdentifier(sizeof current, current));
    const bool store_ready = ok("XStoreCreateContext", XStoreCreateContext(nullptr, &session.context));
    // Ask only for the public Store eligibility status. An unsupported caller
    // or a failed request is not evidence about the account's purchase history.
    if (store_ready) {
        XAsyncBlock preview{};
        XStoreCanAcquireLicenseResult result{};
        if (ok("XStoreCanAcquireLicenseForStoreIdAsync",
               XStoreCanAcquireLicenseForStoreIdAsync(session.context, store, &preview)) &&
            ok("Store preview completion", XAsyncGetStatus(&preview, true)) &&
            ok("XStoreCanAcquireLicenseForStoreIdResult",
               XStoreCanAcquireLicenseForStoreIdResult(&preview, &result))) {
            const char *status = "Unknown";
            switch (result.status) {
            case XStoreCanLicenseStatus::NotLicensableToUser: status = "NotLicensableToUser"; break;
            case XStoreCanLicenseStatus::Licensable: status = "Licensable"; break;
            case XStoreCanLicenseStatus::LicenseActionNotApplicableToProduct:
                status = "LicenseActionNotApplicableToProduct"; break;
            default: break;
            }
            std::cout << "Store preview only: " << status << std::endl;
        } else {
            std::cout << "No Store preview decision returned" << std::endl;
        }
    }
    char resolved[XPACKAGE_IDENTIFIER_MAX_LENGTH + 1]{};
    ok("XStoreQueryPackageIdentifier", XStoreQueryPackageIdentifier(store, sizeof resolved, resolved));
    Match match{store};
    const auto hr = XPackageEnumeratePackages(XPackageKind::Game, XPackageEnumerationScope::ThisAndRelated,
                                               &match, visit);
    if (!ok("XPackageEnumeratePackages(ThisAndRelated)", hr)) {
        match = Match{store};
        if (!ok("XPackageEnumeratePackages(ThisOnly)", XPackageEnumeratePackages(
                XPackageKind::Game, XPackageEnumerationScope::ThisOnly, &match, visit))) {
            std::cout << "No installed identifier obtained. License and mount calls skipped.\n";
            return 4;
        }
    }
    std::cout << "Matching installed games in scope: " << match.count << std::endl;
    if (match.count != 1 || !match.identifier[0]) return 5;
    // The base-game license query is tied to the caller. Never attribute a different
    // game's license to this package or use a DLC license for a base game.
    if (!identified || strcmp(current, match.identifier)) return 6;
    if (!store_ready) return 7;
    XAsyncBlock query{};
    XStoreGameLicense license{};
    if (!ok("XStoreQueryGameLicenseAsync", XStoreQueryGameLicenseAsync(session.context, &query)) ||
        !ok("License status", XAsyncGetStatus(&query, true)) ||
        !ok("XStoreQueryGameLicenseResult", XStoreQueryGameLicenseResult(&query, &license))) return 8;
    std::cout << "Active license: " << license.isActive << std::endl;
    if (!license.isActive) return 9;
    XAsyncBlock mount{};
    if (!ok("XPackageMountWithUiAsync", XPackageMountWithUiAsync(match.identifier, &mount)) ||
        !ok("Mount status", XAsyncGetStatus(&mount, true)) ||
        !ok("XPackageMountWithUiResult", XPackageMountWithUiResult(&mount, &session.mount))) return 10;
    std::cout << "Installed package mounted. Releasing handle.\n";
    return 0;
}
}
