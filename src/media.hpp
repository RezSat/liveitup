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
#include <string_view>
#include <cstdint>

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

// Prefer a pin's own video_list. Page-wide URLs also include recommendations.
using View = std::string_view;
inline void skipSpace(View s, size_t& p) {
    while (p<s.size() && (s[p]==' ' || s[p]=='\t' || s[p]=='\r' || s[p]=='\n')) ++p;
}
inline size_t quotedEnd(View s,size_t p) {
    if(p>=s.size() || s[p]!='"') return View::npos;
    for(++p;p<s.size();++p) {
        if(s[p]=='\\') { if(++p>=s.size()) break; }
        else if(s[p]=='"') return p+1;
    }
    return View::npos;
}
inline size_t valueEnd(View s,size_t p) {
    skipSpace(s,p);
    if(p>=s.size())return View::npos;
    if(s[p]=='"')return quotedEnd(s,p);
    if(s[p]!='{' && s[p]!='[') {
        const auto start=p;
        while(p<s.size() && s[p]!=',' && s[p]!='}' && s[p]!=']' &&
              s[p]!=' ' && s[p]!='\t' && s[p]!='\r' && s[p]!='\n') ++p;
        return p>start?p:View::npos;
    }
    char stack[128]{};
    size_t depth=0;
    for(;p<s.size();++p) {
        if(s[p]=='"') {
            const auto end=quotedEnd(s,p);
            if(end==View::npos)return end;
            p=end-1;
        } else if(s[p]=='{' || s[p]=='[') {
            if(depth==sizeof(stack))return View::npos;
            stack[depth++]=s[p]=='{'?'}':']';
        } else if(s[p]=='}' || s[p]==']') {
            if(!depth || stack[--depth]!=s[p])return View::npos;
            if(!depth)return p+1;
        }
    }
    return View::npos;
}
struct Field { View key,value; };
inline std::vector<Field> fields(View s) {
    std::vector<Field> result;
    size_t p=0;skipSpace(s,p);
    if(p>=s.size()||s[p++]!='{')return {};
    for(;;) {
        skipSpace(s,p);
        if(p>=s.size())return {};
        if(s[p]=='}')return result;
        const auto end=quotedEnd(s,p);
        if(end==View::npos)return {};
        const auto key=s.substr(p+1,end-p-2);
        p=end;skipSpace(s,p);
        if(p>=s.size()||s[p++]!=':')return {};
        skipSpace(s,p);
        const auto stop=valueEnd(s,p);
        if(stop==View::npos)return {};
        result.push_back({key,s.substr(p,stop-p)});
        p=stop;skipSpace(s,p);
        if(p>=s.size())return {};
        if(s[p]=='}')return result;
        if(s[p++]!=',')return {};
    }
}
inline View field(const std::vector<Field>& fs,View key) {
    for(const auto& f:fs)if(f.key==key)return f.value;
    return {};
}
inline View unquote(View s) {
    return s.size()>=2 && s.front()=='"' && s.back()=='"'?s.substr(1,s.size()-2):s;
}
inline unsigned dimension(View s) {
    s=unquote(s);
    if(s.empty()||s.size()>5)return 0;
    unsigned n=0;
    for(char c:s){if(c<'0'||c>'9')return 0;n=n*10+static_cast<unsigned>(c-'0');}
    return n<=16384?n:0;
}
struct Variant { std::wstring url; unsigned width{},height{}; };
inline std::vector<Variant> videoList(View s) {
    std::vector<Variant> result;
    for(const auto& entry:fields(s)) {
        const auto f=fields(entry.value);
        const auto u=wide(std::string(unquote(field(f,"url"))));
        try {
            if(!isMp4(address(u)))continue;
            if(std::any_of(result.begin(),result.end(),[&](const Variant& v){return v.url==u;}))continue;
            result.push_back({u,dimension(field(f,"width")),dimension(field(f,"height"))});
        }catch(const std::runtime_error&){}
    }
    return result;
}
inline std::string pinId(const std::wstring& url) {
    auto path=address(url).path;
    const auto begin=path.find(L"/pin/");
    if(begin==std::wstring::npos)return {};
    path=path.substr(begin+5);
    path=path.substr(0,path.find_first_of(L"/?#"));
    const auto slug=path.rfind(L"--");
    if(slug!=std::wstring::npos)path=path.substr(slug+2);
    if(path.empty()||path.size()>24||!std::all_of(path.begin(),path.end(),[](wchar_t c){return c>=L'0'&&c<=L'9';}))return {};
    return std::string(path.begin(),path.end());
}
inline std::vector<Variant> pinVariants(View s,View id,unsigned depth=0) {
    if(depth>64||s.empty()||id.empty()||s.find(id)==View::npos||s.find("\"video_list\"")==View::npos)return {};
    if(s.front()=='{') {
        const auto f=fields(s);
        if(unquote(field(f,"id"))==id) {
            auto list=videoList(field(fields(field(f,"videos")),"video_list"));
            if(!list.empty())return list;
        }
        for(const auto& e:f) {
            auto list=pinVariants(e.value,id,depth+1);
            if(!list.empty())return list;
        }
    }else if(s.front()=='[') {
        size_t p=1;
        while(p<s.size()) {
            skipSpace(s,p);
            if(p>=s.size()||s[p]==']')break;
            const auto end=valueEnd(s,p);
            if(end==View::npos)break;
            auto list=pinVariants(s.substr(p,end-p),id,depth+1);
            if(!list.empty())return list;
            p=end;skipSpace(s,p);
            if(p>=s.size()||s[p++]!=',')break;
        }
    }
    return {};
}
inline std::vector<Variant> matchingPin(View page,View id) {
    size_t p=0;skipSpace(page,p);
    if(p<page.size()&&(page[p]=='{'||page[p]=='['))return pinVariants(page.substr(p),id);
    p=0;
    while((p=page.find("<script",p))!=View::npos) {
        p=page.find('>',p);
        if(p==View::npos)break;
        ++p;skipSpace(page,p);
        const auto end=page.find("</script",p);
        if(end==View::npos)break;
        if(p<end&&(page[p]=='{'||page[p]=='[')) {
            auto list=pinVariants(page.substr(p,end-p),id);
            if(!list.empty())return list;
        }
        p=end+8;
    }
    return {};
}
struct Hint { std::wstring family; unsigned quality{}; };
inline Hint qualityHint(const std::wstring& url) {
    auto a=address(url);
    auto path=a.path.substr(0,a.path.find_first_of(L"?#"));
    path.resize(path.size()-4); // validated MP4
    const auto separator=path.find_last_of(L"_-");
    unsigned n=0;
    if(separator!=std::wstring::npos && separator+2<path.size() &&
       (path.back()==L'w'||path.back()==L'p'||path.back()==L'h')) {
        const auto token=path.substr(separator+1,path.size()-separator-2);
        if(token.size()<=5) {
            for(auto c:token) {
                if(c<L'0'||c>L'9'){n=0;break;}
                n=n*10+static_cast<unsigned>(c-L'0');
            }
            if(n>=100&&n<=16384)path.resize(separator);else n=0;
        }
    }
    return {a.host+path,n};
}
inline std::vector<std::wstring> ranked(std::vector<Variant> variants) {
    // Dimensions are stronger evidence than a CDN filename convention.
    std::stable_sort(variants.begin(),variants.end(),[](const Variant& a,const Variant& b){
        const auto area=[](const Variant& v)->uint64_t{
            if(v.width&&v.height)return uint64_t(v.width)*v.height;
            const auto n=qualityHint(v.url).quality;
            return uint64_t(n)*n;
        };
        const bool ak=a.width&&a.height,bk=b.width&&b.height;
        if(ak!=bk)return ak;
        return area(a)>area(b);
    });
    std::vector<std::wstring> urls;
    for(auto& v:variants)urls.push_back(std::move(v.url));
    return urls;
}

inline std::vector<std::wstring> candidates(std::string html, const std::string& id = {}) {
    replace(html, R"(\/)", "/");
    replace(html, R"(\u002F)", "/");
    replace(html, R"(\u002f)", "/");
    replace(html, R"(\u0026)", "&");
    replace(html, "&amp;", "&");
    if(!id.empty()) {
        auto list=matchingPin(html,id);
        if(!list.empty())return ranked(std::move(list));
    }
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
        if (urls.size() >= 128) break;
    }
    if(urls.empty())return urls;
    // On pages without a recognizable pin object, retain the original first
    // video's identity instead of promoting an unrelated recommended video.
    size_t key=0;
    while((key=html.find("\"video_list\"",key))!=std::string::npos) {
        key+=12;size_t p=key;skipSpace(html,p);
        if(p>=html.size()||html[p++]!=':')continue;
        skipSpace(html,p);
        const auto end=valueEnd(html,p);
        if(end==View::npos)continue;
        auto list=videoList(View(html).substr(p,end-p));
        if(std::any_of(list.begin(),list.end(),[&](const Variant& v){return v.url==urls.front();}))
            return ranked(std::move(list));
        key=end;
    }
    const auto first=qualityHint(urls.front()).family;
    std::vector<Variant> family;
    for(const auto& url:urls)
        if(qualityHint(url).family==first)family.push_back({url,0,0});
    if(family.size()>1)return ranked(std::move(family));
    // No evidence these URLs are variants; preserve the previous fallback order.
    if(urls.size()>24)urls.resize(24);
    return urls;
}

inline void fetch(std::wstring url, size_t limit, const std::atomic_bool& cancel,
                  const std::function<void(const char*, size_t)>& sink, const Progress& progress,
                  std::wstring* finalUrl = nullptr) {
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
        if(finalUrl)*finalUrl=url;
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
        std::wstring finalUrl;
        fetch(url, maxPage, cancel, [&](const char* p, size_t n){html.append(p,n);}, [](unsigned){}, &finalUrl);
        auto id=pinId(finalUrl);
        if(id.empty())id=pinId(url);
        urls = candidates(std::move(html),id);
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
