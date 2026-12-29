#include "pch.h"

#include "download.h"

#include <bcrypt.h>
#include <winhttp.h>

#include <wil/resource.h> // again, for the handles of the above

#include <fstream>
#include <functional>

namespace lcctl
{
namespace
{

// What a server has answered. The handles are closed in the opposite order.
struct Answer
{
    wil::unique_winhttp_hinternet session;
    wil::unique_winhttp_hinternet connection;
    wil::unique_winhttp_hinternet request;
};

// WinHTTP follows redirections, except from an encrypted connection to one that is not. It uses the proxy that is set
// up in Windows.
Answer Ask(const std::wstring& address, const wchar_t* method)
{
    URL_COMPONENTS parts{sizeof(parts)};
    parts.dwHostNameLength = parts.dwUrlPathLength = parts.dwExtraInfoLength = static_cast<DWORD>(-1);
    THROW_IF_WIN32_BOOL_FALSE(WinHttpCrackUrl(address.c_str(), 0, 0, &parts));
    const std::wstring host(parts.lpszHostName, parts.dwHostNameLength);

    Answer answer;
    answer.session.reset(WinHttpOpen(L"LibreCodec/" _CRT_WIDE(LIBRECODECS_VERSION), WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
                                     WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0));
    THROW_LAST_ERROR_IF_NULL(answer.session);
    answer.connection.reset(WinHttpConnect(answer.session.get(), host.c_str(), parts.nPort, 0));
    THROW_LAST_ERROR_IF_NULL(answer.connection);
    answer.request.reset(WinHttpOpenRequest(answer.connection.get(), method, parts.lpszUrlPath, nullptr,
                                            WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES,
                                            parts.nScheme == INTERNET_SCHEME_HTTPS ? WINHTTP_FLAG_SECURE : 0));
    THROW_LAST_ERROR_IF_NULL(answer.request);
    const HINTERNET request = answer.request.get();
    THROW_IF_WIN32_BOOL_FALSE(
        WinHttpSendRequest(request, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0));
    THROW_IF_WIN32_BOOL_FALSE(WinHttpReceiveResponse(request, nullptr));

    DWORD status = 0;
    DWORD size = sizeof(status);
    THROW_IF_WIN32_BOOL_FALSE(WinHttpQueryHeaders(request, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                                                  WINHTTP_HEADER_NAME_BY_INDEX, &status, &size,
                                                  WINHTTP_NO_HEADER_INDEX));
    // Windows has a text for these.
    THROW_HR_IF(MAKE_HRESULT(SEVERITY_ERROR, FACILITY_HTTP, status), status != HTTP_STATUS_OK);
    return answer;
}

void Receive(const Answer& answer, uint64_t most, const std::function<void(std::span<const uint8_t>)>& take)
{
    std::vector<uint8_t> buffer(64 * 1024);
    uint64_t total = 0;
    for (;;)
    {
        DWORD size = 0;
        THROW_IF_WIN32_BOOL_FALSE(
            WinHttpReadData(answer.request.get(), buffer.data(), static_cast<DWORD>(buffer.size()), &size));
        if (size == 0)
        {
            return;
        }
        total += size;
        THROW_HR_IF(HRESULT_FROM_WIN32(ERROR_FILE_TOO_LARGE), total > most);
        take(std::span<const uint8_t>(buffer.data(), size));
    }
}

} // namespace

std::wstring FollowAddress(const std::wstring& address)
{
    const Answer answer = Ask(address, L"HEAD");
    DWORD size = 0;
    WinHttpQueryOption(answer.request.get(), WINHTTP_OPTION_URL, nullptr, &size);
    THROW_LAST_ERROR_IF(GetLastError() != ERROR_INSUFFICIENT_BUFFER);
    std::wstring result(size / sizeof(wchar_t), L'\0');
    THROW_IF_WIN32_BOOL_FALSE(WinHttpQueryOption(answer.request.get(), WINHTTP_OPTION_URL, result.data(), &size));
    result.resize(wcslen(result.c_str()));
    return result;
}

std::string DownloadText(const std::wstring& address)
{
    constexpr uint64_t kMost = 1024 * 1024;
    std::string text;
    Receive(Ask(address, L"GET"), kMost, [&](std::span<const uint8_t> data) { text.append(data.begin(), data.end()); });
    return text;
}

lc::Checksum DownloadFile(const std::wstring& address, const std::filesystem::path& file)
{
    constexpr uint64_t kMost = 512 * 1024 * 1024;
    wil::unique_bcrypt_hash hash;
    THROW_IF_NTSTATUS_FAILED(BCryptCreateHash(BCRYPT_SHA256_ALG_HANDLE, &hash, nullptr, 0, nullptr, 0, 0));
    std::ofstream output(file, std::ios::binary | std::ios::trunc);
    Receive(Ask(address, L"GET"), kMost, [&](std::span<const uint8_t> data) {
        const auto size = static_cast<ULONG>(data.size());
        THROW_IF_NTSTATUS_FAILED(BCryptHashData(hash.get(), const_cast<PUCHAR>(data.data()), size, 0));
        output.write(reinterpret_cast<const char*>(data.data()), size);
    });
    THROW_HR_IF(HRESULT_FROM_WIN32(ERROR_WRITE_FAULT), !output.flush());
    lc::Checksum checksum{};
    THROW_IF_NTSTATUS_FAILED(BCryptFinishHash(hash.get(), checksum.data(), static_cast<ULONG>(checksum.size()), 0));
    return checksum;
}

} // namespace lcctl
