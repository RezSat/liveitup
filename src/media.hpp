#pragma once
#include <windows.h>
#include <winhttp.h>
#include <winioctl.h>
#include <filesystem>
#include <fstream>
#include <functional>
#include <atomic>
#include <algorithm>
#include <stdexcept>
#include <string>
#include <vector>

namespace media {
namespace fs = std::filesystem;
using Progress = std::function<void(unsigned)>;
constexpr size_t maxVideo = 100u * 1024 * 1024;
constexpr size_t maxPage = 12u * 1024 * 1024;

struct Internet {
    HINTERNET handle;
    explicit Internet(HINTERNET h) : handle(h) {
        if (!h) throw std::runtime_error("Network operation could not start");
    }
    ~Internet() { WinHttpCloseHandle(handle); }
    Internet(const Internet&) = delete;
    Internet& operator=(const Internet&) = delete;
    operator HINTERNET() const { return handle; }
};

inline std::wstring wide(const std::string& s) {
    int n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s.data(), static_cast<int>(s.size()), nullptr, 0);
    if (!n) return {};
    std::wstring out(n, L'\0');
    MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s.data(), static_cast<int>(s.size()), out.data(), n);
    return out;
}

inline bool suffix(const std::wstring& host, const std::wstring& domain) {
    return host == domain || (host.size() > domain.size() &&
        host.compare(host.size() - domain.size(), domain.size(), domain) == 0 &&
        host[host.size() - domain.size() - 1] == L'.');
}
struct Address { std::wstring host, path; bool cdn; };

inline Address address(const std::wstring& url) {
    URL_COMPONENTS parts{};
    parts.dwStructSize = sizeof(parts);
    parts.dwHostNameLength = parts.dwUrlPathLength = parts.dwExtraInfoLength =
        parts.dwUserNameLength = parts.dwPasswordLength = static_cast<DWORD>(-1);
    if (!WinHttpCrackUrl(url.c_str(), 0, 0, &parts) ||
        parts.nScheme != INTERNET_SCHEME_HTTPS || parts.nPort != 443 ||
        parts.dwUserNameLength || parts.dwPasswordLength)
        throw std::runtime_error("Use an HTTPS Pinterest link");
    std::wstring host(parts.lpszHostName, parts.dwHostNameLength);
    std::transform(host.begin(), host.end(), host.begin(), [](wchar_t c){ return static_cast<wchar_t>(towlower(c)); });
    const bool cdn = suffix(host, L"pinimg.com");
    const bool pin = host == L"pin.it" || suffix(host, L"pinterest.com") ||
        suffix(host, L"pinterest.co.uk") || suffix(host, L"pinterest.ca") ||
        suffix(host, L"pinterest.de") || suffix(host, L"pinterest.fr") ||
        suffix(host, L"pinterest.com.au") || suffix(host, L"pinterest.jp");
    if (!cdn && !pin) throw std::runtime_error("Only Pinterest and its media CDN are supported");
    std::wstring path;
    if (parts.dwUrlPathLength) path.assign(parts.lpszUrlPath, parts.dwUrlPathLength);
    if (parts.dwExtraInfoLength) path.append(parts.lpszExtraInfo, parts.dwExtraInfoLength);
    if (path.empty()) path = L"/";
    return {host, path, cdn};
}

inline bool isMp4(const Address& a) {
    const auto end = a.path.find_first_of(L"?#");
    auto path = a.path.substr(0, end);
    return a.cdn && path.size() >= 4 && path.substr(path.size()-4) == L".mp4";
}

inline void replace(std::string& s, const std::string& from, const std::string& to) {
    size_t pos = 0;
    while ((pos = s.find(from, pos)) != std::string::npos) {
        s.replace(pos, from.size(), to);
        pos += to.size();
    }
}

inline std::vector<std::wstring> candidates(std::string html) {
    replace(html, R"(\/)", "/");
    replace(html, R"(\u002F)", "/");
    replace(html, R"(\u002f)", "/");
    replace(html, R"(\u0026)", "&");
    replace(html, "&amp;", "&");
    std::vector<std::wstring> urls;
    size_t pos = 0;
    while ((pos = html.find("https://", pos)) != std::string::npos) {
        auto end = html.find_first_of("\"'<>\\ \r\n\t", pos);
        auto value = wide(html.substr(pos, end == std::string::npos ? end : end-pos));
        pos += 8;
        try {
            if (isMp4(address(value)) && std::find(urls.begin(), urls.end(), value) == urls.end())
                urls.push_back(value);
        } catch (const std::runtime_error&) { /* unrelated URL on the page */ }
        if (urls.size() >= 24) break;
    }
    return urls;
}

inline void fetch(std::wstring url, size_t limit, const std::atomic_bool& cancel,
                  const std::function<void(const char*, size_t)>& sink, const Progress& progress) {
    Internet session(WinHttpOpen(L"LiveItUp/0.1 (Windows desktop)", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,
        WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0));
    WinHttpSetTimeouts(session, 5000, 5000, 10000, 10000);
    for (unsigned redirects = 0; redirects < 8; ++redirects) {
        if (cancel) throw std::runtime_error("Cancelled");
        const auto a = address(url);
        Internet connection(WinHttpConnect(session, a.host.c_str(), 443, 0));
        Internet request(WinHttpOpenRequest(connection, L"GET", a.path.c_str(), nullptr,
            WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE));
        DWORD policy = WINHTTP_OPTION_REDIRECT_POLICY_NEVER;
        if (!WinHttpSetOption(request, WINHTTP_OPTION_REDIRECT_POLICY, &policy, sizeof(policy)))
            throw std::runtime_error("Could not configure safe redirects");
        if (!WinHttpSendRequest(request, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0)
            || !WinHttpReceiveResponse(request, nullptr))
            throw std::runtime_error("Network request failed or timed out");
        DWORD status{}, bytes = sizeof(status);
        if (!WinHttpQueryHeaders(request, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
            WINHTTP_HEADER_NAME_BY_INDEX, &status, &bytes, WINHTTP_NO_HEADER_INDEX))
            throw std::runtime_error("Missing HTTP status");
        if (status >= 300 && status < 400) {
            bytes = 0;
            WinHttpQueryHeaders(request, WINHTTP_QUERY_LOCATION, WINHTTP_HEADER_NAME_BY_INDEX,
                nullptr, &bytes, WINHTTP_NO_HEADER_INDEX);
            if (!bytes || bytes > 65536) throw std::runtime_error("Invalid redirect");
            std::wstring location(bytes / sizeof(wchar_t), L'\0');
            if (!WinHttpQueryHeaders(request, WINHTTP_QUERY_LOCATION, WINHTTP_HEADER_NAME_BY_INDEX,
                location.data(), &bytes, WINHTTP_NO_HEADER_INDEX))
                throw std::runtime_error("Missing redirect");
            location.resize(wcslen(location.c_str()));
            if (location.rfind(L"//", 0) == 0) location = L"https:" + location;
            else if (location.rfind(L"/", 0) == 0) location = L"https://" + a.host + location;
            url = location;
            continue;
        }
        if (status != 200) throw std::runtime_error("Pinterest returned HTTP " + std::to_string(status));
        DWORD length = 0;
        bytes = sizeof(length);
        WinHttpQueryHeaders(request, WINHTTP_QUERY_CONTENT_LENGTH | WINHTTP_QUERY_FLAG_NUMBER,
            WINHTTP_HEADER_NAME_BY_INDEX, &length, &bytes, WINHTTP_NO_HEADER_INDEX);
        if (length > limit) throw std::runtime_error("File exceeds the storage limit");
        char buffer[32768];
        size_t total = 0;
        unsigned last = 101;
        while (!cancel) {
            DWORD got{};
            if (!WinHttpReadData(request, buffer, sizeof(buffer), &got))
                throw std::runtime_error("Download interrupted");
            if (!got) break;
            total += got;
            if (total > limit) throw std::runtime_error("File exceeds the storage limit");
            sink(buffer, got);
            if (length) {
                auto p = static_cast<unsigned>(std::min<size_t>(99, total * 100 / length));
                if (p != last) { progress(p); last = p; }
            }
        }
        if (cancel) throw std::runtime_error("Cancelled");
        if (!total || (length && total != length)) throw std::runtime_error("Incomplete download");
        return;
    }
    throw std::runtime_error("Too many redirects");
}

inline bool validMp4(const fs::path& path) {
    std::ifstream in(path, std::ios::binary);
    char b[12]{};
    return static_cast<bool>(in.read(b, sizeof(b))) &&
        std::string(b+4, 4) == "ftyp";
}

inline void compress(const fs::path& path) {
    HANDLE f = CreateFileW(path.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr,
        OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) return;
    USHORT format = COMPRESSION_FORMAT_DEFAULT;
    DWORD done{};
    // MP4 is already compressed. NTFS may decline to allocate fewer clusters.
    DeviceIoControl(f, FSCTL_SET_COMPRESSION, &format, sizeof(format), nullptr, 0, &done, nullptr);
    CloseHandle(f);
}

inline void download(const std::wstring& url, const fs::path& dest,
                     const std::atomic_bool& cancel, const Progress& progress) {
    std::vector<std::wstring> urls;
    if (isMp4(address(url))) urls.push_back(url);
    else {
        std::string html;
        fetch(url, maxPage, cancel, [&](const char* p, size_t n){html.append(p,n);}, [](unsigned){});
        urls = candidates(std::move(html));
    }
    if (urls.empty()) throw std::runtime_error("No public MP4 found. Try a direct Pinterest MP4 link or import a local MP4.");
    const auto partial = fs::path(dest.wstring() + L".part");
    std::string error = "No usable MP4";
    for (const auto& candidate : urls) {
        if (cancel) break;
        try {
            std::ofstream out(partial, std::ios::binary | std::ios::trunc);
            if (!out) throw std::runtime_error("Cannot write to the wallpaper folder");
            fetch(candidate, maxVideo, cancel, [&](const char* p, size_t n){
                out.write(p, static_cast<std::streamsize>(n));
                if (!out) throw std::runtime_error("Disk write failed");
            }, progress);
            out.close();
            if (!out || !validMp4(partial)) throw std::runtime_error("Response was not an MP4");
            if (cancel) throw std::runtime_error("Cancelled");
            compress(partial);
            fs::rename(partial, dest);
            progress(100);
            return;
        } catch (const std::exception& e) {
            error = e.what();
            std::error_code ec;
            fs::remove(partial, ec);
        }
    }
    throw std::runtime_error(cancel ? "Cancelled" : error);
}

inline unsigned long long allocated(const fs::path& path) {
    DWORD high{};
    SetLastError(NO_ERROR);
    DWORD low = GetCompressedFileSizeW(path.c_str(), &high);
    if (low == INVALID_FILE_SIZE && GetLastError() != NO_ERROR) return fs::file_size(path);
    return (static_cast<unsigned long long>(high) << 32) | low;
}
}
