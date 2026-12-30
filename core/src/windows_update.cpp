#include <diskcity/windows_update.hpp>

#include <windows.h>
#include <bcrypt.h>
#include <winhttp.h>

#include <memory>
#include <system_error>
#include <vector>

namespace diskcity {
namespace fs = std::filesystem;
namespace {

struct CloseInternet {
    void operator()(void* h) const { WinHttpCloseHandle(h); }
};
using Internet = std::unique_ptr<void, CloseInternet>;
struct CloseFile {
    void operator()(void* h) const { CloseHandle(h); }
};
using File = std::unique_ptr<void, CloseFile>;

File open_file(const fs::path& path, DWORD access, DWORD share, DWORD how) {
    HANDLE h = CreateFileW(path.c_str(), access, share, nullptr, how, FILE_ATTRIBUTE_NORMAL, nullptr);
    return File(h == INVALID_HANDLE_VALUE ? nullptr : h);
}

class Sha256 {
public:
    Sha256() { ok_ = BCryptCreateHash(BCRYPT_SHA256_ALG_HANDLE, &hash_, nullptr, 0, nullptr, 0, 0) == 0; }
    ~Sha256() {
        if (hash_) BCryptDestroyHash(hash_);
    }
    Sha256(const Sha256&) = delete;
    Sha256& operator=(const Sha256&) = delete;
    void add(const char* data, DWORD size) {
        ok_ = ok_ && BCryptHashData(hash_, reinterpret_cast<PUCHAR>(const_cast<char*>(data)), size, 0) == 0;
    }
    std::string text() { // пусто при ошибке, поэтому ни с чем не совпадёт
        unsigned char sum[32];
        if (!ok_ || BCryptFinishHash(hash_, sum, sizeof sum, 0) != 0) return {};
        std::string out;
        for (const unsigned char b : sum) {
            out += "0123456789abcdef"[b >> 4];
            out += "0123456789abcdef"[b & 15];
        }
        return out;
    }

private:
    BCRYPT_HASH_HANDLE hash_ = nullptr;
    bool ok_ = false;
};

bool matches(HANDLE file, const UpdateInfo& info) {
    LARGE_INTEGER size{};
    if (!GetFileSizeEx(file, &size) || std::uint64_t(size.QuadPart) != info.size) return false;
    Sha256 sum;
    std::vector<char> buf(1 << 16);
    for (DWORD got = 0;;) {
        if (!ReadFile(file, buf.data(), DWORD(buf.size()), &got, nullptr)) return false;
        if (got == 0) break;
        sum.add(buf.data(), got);
    }
    return sum.text() == info.sha256;
}

// Читает адрес кусками. use возвращает false, чтобы прервать.
template <class F>
bool get(const std::string& address, std::string& problem, F use) {
    const std::wstring url(address.begin(), address.end()); // адрес свой, только ASCII
    URL_COMPONENTS parts{};
    parts.dwStructSize = sizeof parts;
    parts.dwHostNameLength = parts.dwUrlPathLength = DWORD(-1);
    if (!WinHttpCrackUrl(url.c_str(), 0, 0, &parts)) return problem = "неверный адрес", false;
    const std::wstring host(parts.lpszHostName, parts.dwHostNameLength);
    const auto failed = [&](const char* what) {
        problem = std::string(what) + ", ошибка " + std::to_string(GetLastError());
        return false;
    };
    // В заголовках только имя программы: ни версии, ни сведений о компьютере.
    const Internet session(WinHttpOpen(L"DiskCity", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, nullptr, nullptr, 0));
    if (!session) return failed("нет доступа к сети");
    WinHttpSetTimeouts(session.get(), 15000, 15000, 15000, 30000);
    const Internet connection(WinHttpConnect(session.get(), host.c_str(), parts.nPort, 0));
    if (!connection) return failed("нет связи");
    // С https на http WinHTTP по умолчанию не переходит.
    const Internet request(WinHttpOpenRequest(connection.get(), L"GET", parts.lpszUrlPath, nullptr, WINHTTP_NO_REFERER,
                                              WINHTTP_DEFAULT_ACCEPT_TYPES,
                                              parts.nScheme == INTERNET_SCHEME_HTTPS ? WINHTTP_FLAG_SECURE : 0));
    if (!request || !WinHttpSendRequest(request.get(), WINHTTP_NO_ADDITIONAL_HEADERS, 0, nullptr, 0, 0, 0) ||
        !WinHttpReceiveResponse(request.get(), nullptr))
        return failed("нет связи с GitHub");
    DWORD status = 0, size = sizeof status;
    WinHttpQueryHeaders(request.get(), WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX,
                        &status, &size, WINHTTP_NO_HEADER_INDEX);
    if (status != 200) return problem = "GitHub ответил " + std::to_string(status), false;
    std::vector<char> buf(1 << 16);
    for (DWORD got = 0;;) {
        if (!WinHttpReadData(request.get(), buf.data(), DWORD(buf.size()), &got)) return failed("связь прервалась");
        if (got == 0) return true;
        if (!use(buf.data(), got)) return false;
    }
}

} // namespace

std::optional<UpdateInfo> latest_release(const std::string& releases, std::string& problem) {
    std::string text;
    if (!get(releases + "/latest/download/update.txt", problem, [&](const char* data, DWORD n) {
            text.append(data, n);
            if (text.size() <= 4096) return true;
            problem = "непонятное описание выпуска";
            return false;
        }))
        return std::nullopt;
    auto info = parse_update(text);
    if (!info) problem = "непонятное описание выпуска";
    return info;
}

fs::path download_setup(const std::string& releases, const UpdateInfo& info, const fs::path& folder, std::string& problem) {
    std::error_code ec;
    fs::create_directories(folder, ec);
    const fs::path ready = folder / ("DiskCity-" + info.version + "-setup.exe");
    // Старые установщики больше не нужны. Чужая незаконченная загрузка открыта и не сотрётся.
    for (fs::directory_iterator it(folder, ec), end; !ec && it != end; it.increment(ec)) {
        const auto kind = it->path().extension();
        std::error_code ignored;
        if (it->path() != ready && (kind == L".exe" || kind == L".part")) fs::remove(it->path(), ignored);
    }
    if (const File have = open_file(ready, GENERIC_READ, FILE_SHARE_READ, OPEN_EXISTING); have && matches(have.get(), info))
        return ready;

    const fs::path part = folder / ("DiskCity-" + std::to_string(GetCurrentProcessId()) + ".part");
    File out = open_file(part, GENERIC_WRITE, 0, CREATE_ALWAYS);
    if (!out) return problem = "не удалось записать файл", fs::path{};
    Sha256 sum;
    std::uint64_t total = 0;
    bool ok = get(releases + "/download/v" + info.version + "/" + kSetupName, problem, [&](const char* data, DWORD n) {
        total += n;
        DWORD wrote = 0;
        if (total > info.size) problem = "файл не совпал с описанием";
        else if (!WriteFile(out.get(), data, n, &wrote, nullptr) || wrote != n) problem = "не удалось записать файл";
        sum.add(data, n);
        return problem.empty();
    });
    out.reset();
    if (ok && (total != info.size || sum.text() != info.sha256)) {
        problem = "файл не совпал с описанием";
        ok = false;
    }
    if (ok && !MoveFileExW(part.c_str(), ready.c_str(), MOVEFILE_REPLACE_EXISTING)) {
        problem = "не удалось записать файл";
        ok = false;
    }
    if (!ok) fs::remove(part, ec);
    return ok ? ready : fs::path{};
}

bool run_setup(const fs::path& setup, const UpdateInfo& info, const std::wstring& arguments) {
    // Держим открытым до запуска: писать в файл и удалить его в это время нельзя.
    const File lock = open_file(setup, GENERIC_READ, FILE_SHARE_READ, OPEN_EXISTING);
    if (!lock || !matches(lock.get(), info)) return false;
    std::wstring command = L"\"" + setup.wstring() + L"\" " + arguments;
    STARTUPINFOW start{};
    start.cb = sizeof start;
    PROCESS_INFORMATION process{};
    if (!CreateProcessW(setup.c_str(), command.data(), nullptr, nullptr, FALSE, 0, nullptr,
                        setup.parent_path().c_str(), &start, &process))
        return false;
    CloseHandle(process.hThread);
    CloseHandle(process.hProcess);
    return true;
}

} // namespace diskcity
