#include <diskcity/windows_trash.hpp>

#include <diskcity/windows_fs.hpp>

#include <windows.h>
#include <objbase.h>
#include <sherrors.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shobjidl.h>

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <iterator>

#ifndef FILE_ATTRIBUTE_RECALL_ON_DATA_ACCESS
#define FILE_ATTRIBUTE_RECALL_ON_DATA_ACCESS 0x00400000
#endif
#ifndef FILE_FLAG_OPEN_NO_RECALL
#define FILE_FLAG_OPEN_NO_RECALL 0x00100000
#endif

namespace diskcity {
namespace {

const wchar_t* w(const std::u16string& s) { return reinterpret_cast<const wchar_t*>(s.c_str()); }
std::u16string u16(const wchar_t* s) { return reinterpret_cast<const char16_t*>(s); }

struct Handle {
    HANDLE h = INVALID_HANDLE_VALUE;
    explicit Handle(HANDLE handle) : h(handle) {}
    ~Handle() { if (*this) CloseHandle(h); }
    Handle(const Handle&) = delete;
    Handle& operator=(const Handle&) = delete;
    explicit operator bool() const { return h != INVALID_HANDLE_VALUE; }
};

// Оболочке Windows нужен свой COM-поток.
struct Com {
    HRESULT hr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    ~Com() { if (SUCCEEDED(hr)) CoUninitialize(); }
};

template <class T>
struct Ref {
    T* p = nullptr;
    Ref() = default;
    ~Ref() { if (p) p->Release(); }
    Ref(const Ref&) = delete;
    Ref& operator=(const Ref&) = delete;
    T* operator->() const { return p; }
};

HANDLE open(const std::u16string& path, DWORD access) {
    // OPEN_REPARSE_POINT и NO_RECALL: ссылка откроется сама, а облачный файл не скачается.
    return CreateFileW(w(extended_path(path)), access,
                       FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
                       FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_OPEN_NO_RECALL,
                       nullptr);
}

// Настоящий путь: без subst, ссылок в середине и коротких имён вида PROGRA~1.
std::u16string final_path(HANDLE h) {
    std::u16string out(32768, u'\0');
    const DWORD n = GetFinalPathNameByHandleW(h, reinterpret_cast<wchar_t*>(out.data()),
                                              DWORD(out.size()), FILE_NAME_NORMALIZED | VOLUME_NAME_DOS);
    if (n == 0 || n >= out.size()) return {};
    out.resize(n);
    // Только снимаем префикс. normalize_root заодно «исправил» бы имя с точкой на конце.
    if (out.starts_with(u"\\\\?\\UNC\\")) return u"\\\\" + out.substr(8);
    return out.starts_with(u"\\\\?\\") ? out.substr(4) : std::u16string{};
}

std::u16string real_folder(const std::u16string& path) {
    const Handle h(open(path, FILE_READ_ATTRIBUTES));
    const std::u16string real = h ? final_path(h.h) : std::u16string{};
    return real.empty() ? path : real;
}

const ProtectedPlaces& protected_places() {
    static const ProtectedPlaces places = [] {
        ProtectedPlaces p;
        const auto add = [&](std::u16string path) {
            if (path.empty()) return;
            p.folders.push_back(real_folder(path));
            p.folders.push_back(std::move(path));
        };
        wchar_t windows[MAX_PATH] = L"";
        GetSystemWindowsDirectoryW(windows, MAX_PATH);
        add(u16(windows));
        for (const KNOWNFOLDERID& id : {FOLDERID_Windows, FOLDERID_ProgramFiles, FOLDERID_ProgramFilesX64,
                                        FOLDERID_ProgramFilesX86, FOLDERID_ProgramData}) {
            PWSTR path = nullptr;
            if (SUCCEEDED(SHGetKnownFolderPath(id, 0, nullptr, &path))) add(u16(path));
            CoTaskMemFree(path);
        }
        p.system_drive = u16(windows).substr(0, 3);
        // Если Windows не назвала папку, защищаем её по обычному имени.
        for (const char16_t* name : {u"Windows", u"Program Files", u"Program Files (x86)", u"ProgramData"})
            p.folders.push_back(p.system_drive + name);
        return p;
    }();
    return places;
}

DWORD setting(HKEY root, const std::wstring& key, const wchar_t* name, DWORD otherwise) {
    DWORD value = 0, size = sizeof value;
    return RegGetValueW(root, key.c_str(), name, RRF_RT_REG_DWORD, nullptr, &value, &size) == ERROR_SUCCESS
               ? value : otherwise;
}

TrashRefusal check_recycle_bin(TrashCheck& c) {
    if (c.path.starts_with(u"\\\\")) return TrashRefusal::NetworkDrive;
    wchar_t volume[MAX_PATH + 1] = L"", guid[MAX_PATH + 1] = L"";
    if (!GetVolumePathNameW(w(c.path), volume, DWORD(std::size(volume)))) return TrashRefusal::Failed;
    switch (GetDriveTypeW(volume)) {
    case DRIVE_FIXED: break;
    case DRIVE_REMOTE: return TrashRefusal::NetworkDrive;
    default: return TrashRefusal::RemovableDrive;
    }
    ULARGE_INTEGER total{};
    if (!GetVolumeNameForVolumeMountPointW(volume, guid, DWORD(std::size(guid))) ||
        !GetDiskFreeSpaceExW(volume, nullptr, &total, nullptr))
        return TrashRefusal::Failed;
    // \\?\Volume{...}\ -> {...}
    std::wstring name = guid;
    const auto from = name.find(L'{'), to = name.find(L'}');
    if (from == name.npos || to == name.npos) return TrashRefusal::Failed;
    name = name.substr(from, to - from + 1);

    const std::wstring explorer = L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\BitBucket\\Volume\\" + name;
    const std::wstring policy = L"Software\\Microsoft\\Windows\\CurrentVersion\\Policies\\Explorer";
    if (setting(HKEY_CURRENT_USER, explorer, L"NukeOnDelete", 0) ||
        setting(HKEY_CURRENT_USER, policy, L"NoRecycleFiles", 0) ||
        setting(HKEY_LOCAL_MACHINE, policy, L"NoRecycleFiles", 0))
        return TrashRefusal::BinDisabled;
    const DWORD megabytes = setting(HKEY_CURRENT_USER, explorer, L"MaxCapacity", 0xffffffff);
    c.bin_capacity = megabytes != 0xffffffff ? std::uint64_t(megabytes) << 20
                                             : default_bin_capacity(total.QuadPart);
    for (const HKEY root : {HKEY_CURRENT_USER, HKEY_LOCAL_MACHINE})
        if (const DWORD percent = setting(root, policy, L"RecycleBinSize", 100); percent < 100)
            c.bin_capacity = std::min<std::uint64_t>(c.bin_capacity, total.QuadPart / 100 * percent);

    SHQUERYRBINFO bin{};
    bin.cbSize = sizeof bin;
    // У диска, с которого ещё ничего не удаляли, корзины нет: она пуста.
    if (SUCCEEDED(SHQueryRecycleBinW(volume, &bin)))
        c.bin_used = std::uint64_t(std::max<__int64>(bin.i64Size, 0));
    return check_bin(c.size, c.bin_used, c.bin_capacity);
}

// folder_size: проверяем папку такого размера, а не файл.
TrashRefusal inspect(const std::u16string& path, TrashCheck& c, const std::uint64_t* folder_size = nullptr) {
    const Handle file(open(path, FILE_READ_ATTRIBUTES));
    if (!file) {
        switch (GetLastError()) {
        case ERROR_FILE_NOT_FOUND:
        case ERROR_PATH_NOT_FOUND: return TrashRefusal::NotFound;
        case ERROR_ACCESS_DENIED: return TrashRefusal::Denied;
        case ERROR_SHARING_VIOLATION: return TrashRefusal::Busy;
        default: return TrashRefusal::Failed;
        }
    }
    BY_HANDLE_FILE_INFORMATION info{};
    FILE_ATTRIBUTE_TAG_INFO tag{};
    FILE_ID_INFO id{};
    if (!GetFileInformationByHandle(file.h, &info) ||
        !GetFileInformationByHandleEx(file.h, FileAttributeTagInfo, &tag, sizeof tag) ||
        !GetFileInformationByHandleEx(file.h, FileIdInfo, &id, sizeof id))
        return TrashRefusal::Failed;
    c.size = std::uint64_t(info.nFileSizeHigh) << 32 | info.nFileSizeLow;
    c.written = std::uint64_t(info.ftLastWriteTime.dwHighDateTime) << 32 | info.ftLastWriteTime.dwLowDateTime;
    c.mtime = std::int64_t(c.written / 10000000) - 11644473600LL;
    c.volume = id.VolumeSerialNumber;
    static_assert(sizeof id.FileId == sizeof c.id);
    std::memcpy(c.id.data(), &id.FileId, sizeof c.id);

    const DWORD attributes = info.dwFileAttributes;
    if (attributes & FILE_ATTRIBUTE_REPARSE_POINT) {
        if (IsReparseTagNameSurrogate(tag.ReparseTag)) return TrashRefusal::Link;
        c.synced = (tag.ReparseTag & 0xffff0fff) == 0x9000001a; // IO_REPARSE_TAG_CLOUD_*
    }
    if (bool(attributes & FILE_ATTRIBUTE_DIRECTORY) != (folder_size != nullptr)) return TrashRefusal::NotAFile;
    if (folder_size) c.size = *folder_size;
    if (attributes & (FILE_ATTRIBUTE_RECALL_ON_DATA_ACCESS | FILE_ATTRIBUTE_OFFLINE))
        return TrashRefusal::CloudOnly;

    // Дальше работаем только с настоящим путём: его покажет вопрос и его удалим.
    const std::u16string real = final_path(file.h);
    if (real.empty()) return TrashRefusal::Failed;
    c.path = real;
    if (const auto place = check_place(real, protected_places()); place != TrashRefusal::None) return place;
    // Папка, внутри которой лежит защищённая, тоже под запретом.
    if (folder_size)
        for (const auto& folder : protected_places().folders)
            if (is_inside(folder, real)) return TrashRefusal::SystemFolder;

    // Проводник отбросил бы точку на конце имени и удалил бы соседний файл.
    wchar_t shell[32768];
    const DWORD n = GetFullPathNameW(w(real), DWORD(std::size(shell)), shell, nullptr);
    if (n == 0 || n >= std::size(shell) || u16(shell) != real) return TrashRefusal::BadName;
    // Проверено: файл с путём от 260 знаков Windows стирает мимо корзины и молчит, даже
    // если просить предупредить.
    if (real.size() >= MAX_PATH) return TrashRefusal::PathTooLong;

    if (const auto bin = check_recycle_bin(c); bin != TrashRefusal::None) return bin;

    // Право удалить проверяем без удаления: просто открываем файл с этим правом.
    if (const Handle rights(open(real, DELETE)); !rights)
        return GetLastError() == ERROR_SHARING_VIOLATION ? TrashRefusal::Busy : TrashRefusal::Denied;
    return TrashRefusal::None;
}

TrashRefusal reason(HRESULT hr) {
    switch (hr) {
    case COPYENGINE_E_SHARING_VIOLATION_SRC:
    case HRESULT_FROM_WIN32(ERROR_SHARING_VIOLATION): return TrashRefusal::Busy;
    case COPYENGINE_E_REQUIRES_ELEVATION:
    case COPYENGINE_E_ACCESS_DENIED_SRC:
    case HRESULT_FROM_WIN32(ERROR_ACCESS_DENIED): return TrashRefusal::Denied;
    case COPYENGINE_E_RECYCLE_FORCE_NUKE:
    case COPYENGINE_E_RECYCLE_BIN_NOT_FOUND: return TrashRefusal::BinDisabled;
    case COPYENGINE_E_RECYCLE_PATH_TOO_LONG: return TrashRefusal::PathTooLong;
    default: return TrashRefusal::Failed;
    }
}

// Последняя проверка: Windows сама сообщает, как собирается удалить файл. Всё,
// кроме перемещения в корзину ровно этого файла, останавливаем.
class Guard final : public IFileOperationProgressSink {
public:
    explicit Guard(const std::u16string& path) : path_(path) {}
    virtual ~Guard() = default;
    HRESULT result = S_OK;
    TrashRefusal stopped = TrashRefusal::None;

    STDMETHODIMP PreDeleteItem(DWORD flags, IShellItem* item) override {
        PWSTR name = nullptr;
        const bool same = item && SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &name)) &&
                          CompareStringOrdinal(name, -1, w(path_), -1, TRUE) == CSTR_EQUAL;
        CoTaskMemFree(name);
        if (!same) stopped = TrashRefusal::BadName;
        else if (!(flags & TSF_DELETE_RECYCLE_IF_POSSIBLE)) stopped = TrashRefusal::BinDisabled;
        return stopped == TrashRefusal::None ? S_OK : E_ABORT;
    }
    STDMETHODIMP PostDeleteItem(DWORD, IShellItem*, HRESULT hr, IShellItem*) override {
        result = hr;
        return S_OK;
    }

    STDMETHODIMP StartOperations() override { return S_OK; }
    STDMETHODIMP FinishOperations(HRESULT) override { return S_OK; }
    // Ничего, кроме удаления, здесь происходить не должно.
    STDMETHODIMP PreRenameItem(DWORD, IShellItem*, LPCWSTR) override { return E_ABORT; }
    STDMETHODIMP PostRenameItem(DWORD, IShellItem*, LPCWSTR, HRESULT, IShellItem*) override { return S_OK; }
    STDMETHODIMP PreMoveItem(DWORD, IShellItem*, IShellItem*, LPCWSTR) override { return E_ABORT; }
    STDMETHODIMP PostMoveItem(DWORD, IShellItem*, IShellItem*, LPCWSTR, HRESULT, IShellItem*) override { return S_OK; }
    STDMETHODIMP PreCopyItem(DWORD, IShellItem*, IShellItem*, LPCWSTR) override { return E_ABORT; }
    STDMETHODIMP PostCopyItem(DWORD, IShellItem*, IShellItem*, LPCWSTR, HRESULT, IShellItem*) override { return S_OK; }
    STDMETHODIMP PreNewItem(DWORD, IShellItem*, LPCWSTR) override { return E_ABORT; }
    STDMETHODIMP PostNewItem(DWORD, IShellItem*, LPCWSTR, LPCWSTR, DWORD, HRESULT, IShellItem*) override { return S_OK; }
    STDMETHODIMP UpdateProgress(UINT, UINT) override { return S_OK; }
    STDMETHODIMP ResetTimer() override { return S_OK; }
    STDMETHODIMP PauseTimer() override { return S_OK; }
    STDMETHODIMP ResumeTimer() override { return S_OK; }

    STDMETHODIMP QueryInterface(REFIID id, void** out) override {
        if (!out) return E_POINTER;
        const bool known = IsEqualIID(id, __uuidof(IUnknown)) || IsEqualIID(id, __uuidof(IFileOperationProgressSink));
        *out = known ? static_cast<IFileOperationProgressSink*>(this) : nullptr;
        if (known) AddRef();
        return known ? S_OK : E_NOINTERFACE;
    }
    STDMETHODIMP_(ULONG) AddRef() override { return ++count_; }
    STDMETHODIMP_(ULONG) Release() override {
        const ULONG left = --count_;
        if (left == 0) delete this;
        return left;
    }

private:
    const std::u16string path_;
    std::atomic<ULONG> count_{1};
};

} // namespace

TrashCheck check_trash(const std::u16string& path) {
    TrashCheck c;
    c.path = path;
    c.refusal = inspect(path, c);
    return c;
}

namespace {
TrashResult move_checked(const TrashCheck& asked, const std::uint64_t* folder_size) {
    using State = TrashResult::State;
    const auto kept = [](TrashRefusal why) { return TrashResult{State::Kept, why}; };
    if (!asked.ok()) return kept(asked.refusal);

    // Держим файл открытым: пока он открыт, папки над ним нельзя подменить, а
    // потом по нему видно, куда файл попал. Самому удалению это не мешает.
    const Handle file(open(asked.path, FILE_READ_ATTRIBUTES));
    TrashCheck now;
    now.path = asked.path;
    now.refusal = inspect(asked.path, now, folder_size);
    if (!now.ok()) return kept(now.refusal);
    FILE_ID_INFO id{};
    if (!file || !GetFileInformationByHandleEx(file.h, FileIdInfo, &id, sizeof id)) return kept(TrashRefusal::Failed);
    if (now.path != asked.path || now.id != asked.id || now.volume != asked.volume || now.size != asked.size ||
        now.written != asked.written || std::memcmp(&id.FileId, asked.id.data(), sizeof id.FileId) != 0)
        return kept(TrashRefusal::Changed);

    const Com com;
    Ref<IFileOperation> operation;
    Ref<IShellItem> item;
    Ref<Guard> guard;
    guard.p = new Guard(asked.path);
    HRESULT hr = CoCreateInstance(CLSID_FileOperation, nullptr, CLSCTX_ALL, IID_PPV_ARGS(&operation.p));
    // Без запроса прав администратора. WANTNUKEWARNING: если файл вопреки проверкам не
    // помещается, Windows спросит сама, а без этого флага стёрла бы его молча. NO_CONNECTED_ELEMENTS:
    // вместе со страницей .html не уходит её папка с картинками.
    if (SUCCEEDED(hr))
        hr = operation->SetOperationFlags(FOF_NOCONFIRMATION | FOF_NOERRORUI | FOF_SILENT |
                                          FOF_NO_CONNECTED_ELEMENTS | FOF_WANTNUKEWARNING |
                                          FOFX_RECYCLEONDELETE | FOFX_ADDUNDORECORD | FOFX_EARLYFAILURE);
    if (SUCCEEDED(hr)) hr = SHCreateItemFromParsingName(w(asked.path), nullptr, IID_PPV_ARGS(&item.p));
    if (SUCCEEDED(hr)) hr = operation->DeleteItem(item.p, guard.p);
    if (SUCCEEDED(hr)) hr = operation->PerformOperations();
    std::fprintf(stderr, "DiskCity: корзина: операция 0x%08lx, файл 0x%08lx\n", static_cast<unsigned long>(hr),
                 static_cast<unsigned long>(guard->result));

    // Верим не ответу, а самому файлу.
    const std::u16string where = final_path(file.h);
    if (check_place(where, {}) == TrashRefusal::InRecycleBin) return {State::Moved, TrashRefusal::None};
    if (const Handle again(open(asked.path, FILE_READ_ATTRIBUTES)); again)
        return kept(guard->stopped != TrashRefusal::None ? guard->stopped
                                                         : reason(FAILED(guard->result) ? guard->result : hr));
    return {State::Lost, TrashRefusal::Failed};
}

class BinMover final : public Mover {
public:
    Moved move(const std::u16string& path, bool folder, std::uint64_t size) override {
        Moved m;
        m.check.path = path;
        m.check.refusal = inspect(path, m.check, folder ? &size : nullptr);
        m.result = move_checked(m.check, folder ? &size : nullptr);
        return m;
    }
};
} // namespace

TrashResult move_to_trash(const TrashCheck& check) { return move_checked(check, nullptr); }
std::shared_ptr<Mover> make_bin_mover() { return std::make_shared<BinMover>(); }

std::vector<std::u16string> system_folders() { return protected_places().folders; }

bool show_in_explorer(const std::u16string& path) {
    const Com com;
    // Такое имя Проводник понял бы неправильно, тогда открываем папку без выделения.
    wchar_t plain[32768];
    const DWORD n = GetFullPathNameW(w(path), DWORD(std::size(plain)), plain, nullptr);
    const bool exact = n > 0 && n < std::size(plain) && u16(plain) == path;
    PIDLIST_ABSOLUTE item = nullptr;
    const std::u16string parent = path.substr(0, std::max<std::size_t>(path.rfind(u'\\') + 1, 3));
    HRESULT hr = SHParseDisplayName(w(exact ? path : parent), nullptr, &item, 0, nullptr);
    if (FAILED(hr) && exact) hr = SHParseDisplayName(w(parent), nullptr, &item, 0, nullptr);
    if (SUCCEEDED(hr)) hr = SHOpenFolderAndSelectItems(item, 0, nullptr, 0);
    CoTaskMemFree(item);
    return SUCCEEDED(hr);
}

bool open_recycle_bin() {
    const Com com;
    return reinterpret_cast<INT_PTR>(ShellExecuteW(nullptr, L"open", L"shell:RecycleBinFolder", nullptr, nullptr,
                                                   SW_SHOWNORMAL)) > 32;
}

} // namespace diskcity
