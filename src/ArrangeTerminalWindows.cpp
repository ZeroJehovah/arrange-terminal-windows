#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#define _WIN32_WINNT 0x0A00

#include <windows.h>
#include <dwmapi.h>
#include <uiautomation.h>
#include <objbase.h>
#include <oleauto.h>
#include <shellapi.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <cwctype>
#include <cstdint>
#include <fstream>
#include <iterator>
#include <memory>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#ifndef DWMWA_EXTENDED_FRAME_BOUNDS
#define DWMWA_EXTENDED_FRAME_BOUNDS 9
#endif
#ifndef DWMWA_WINDOW_CORNER_PREFERENCE
#define DWMWA_WINDOW_CORNER_PREFERENCE 33
#endif
#ifndef DWMWCP_ROUND
#define DWMWCP_ROUND 2
#endif

namespace arrange {

using Clock = std::chrono::steady_clock;

struct AppError {
    std::wstring message;
    explicit AppError(const std::wstring& value) : message(value) {}
    explicit AppError(const wchar_t* value) : message(value) {}
};

struct Config {
    int rows = 2;
    int columns = 3;
    int defaultOuterWidthAt96Dpi = 1129;
    int defaultOuterHeightAt96Dpi = 635;
};

struct TerminalWindow {
    HWND handle = nullptr;
    long long id = 0;
    std::wstring title;
    bool minimized = false;
    bool maximized = false;
};

struct ButtonInfo {
    long long id = 0;
    double x = 0.0;
    double y = 0.0;
};

struct FrameInsets {
    int left = 0;
    int top = 0;
    int right = 0;
    int bottom = 0;
};

struct TargetPosition {
    TerminalWindow window;
    int row = 0;
    int column = 0;
    int visibleX = 0;
    int visibleY = 0;
    int visibleWidth = 0;
    int visibleHeight = 0;
    int outerX = 0;
    int outerY = 0;
};

struct Rect {
    int left = 0;
    int top = 0;
    int right = 0;
    int bottom = 0;
    int width() const { return right - left; }
    int height() const { return bottom - top; }
};

static std::wstring JoinPath(const std::wstring& directory, const wchar_t* name)
{
    if (directory.empty())
        return name;
    if (directory.back() == L'\\' || directory.back() == L'/')
        return directory + name;
    return directory + L"\\" + name;
}

static std::wstring GetExecutableDirectory()
{
    std::vector<wchar_t> buffer(32768);
    const DWORD length = GetModuleFileNameW(nullptr, buffer.data(), static_cast<DWORD>(buffer.size()));
    if (length == 0 || length >= buffer.size())
        return L".";
    std::wstring path(buffer.data(), length);
    const auto slash = path.find_last_of(L"\\/");
    return slash == std::wstring::npos ? L"." : path.substr(0, slash);
}

static std::string WideToUtf8(const std::wstring& value)
{
    if (value.empty())
        return std::string();
    const int length = WideCharToMultiByte(
        CP_UTF8, 0, value.c_str(), static_cast<int>(value.size()), nullptr, 0, nullptr, nullptr);
    if (length <= 0)
        return std::string();
    std::string result(static_cast<size_t>(length), '\0');
    WideCharToMultiByte(
        CP_UTF8, 0, value.c_str(), static_cast<int>(value.size()), &result[0], length, nullptr, nullptr);
    return result;
}

static std::string ReadUtf8File(const std::wstring& path)
{
    HANDLE file = CreateFileW(
        path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
        OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE)
        return std::string();
    LARGE_INTEGER size{};
    if (!GetFileSizeEx(file, &size) || size.QuadPart < 0 || size.QuadPart > 16 * 1024 * 1024) {
        CloseHandle(file);
        return std::string();
    }
    std::string result(static_cast<size_t>(size.QuadPart), '\0');
    DWORD read = 0;
    if (!result.empty())
        ReadFile(file, &result[0], static_cast<DWORD>(result.size()), &read, nullptr);
    CloseHandle(file);
    result.resize(read);
    return result;
}

static void AppendUtf8File(const std::wstring& path, const std::wstring& text)
{
    try {
        HANDLE file = CreateFileW(
            path.c_str(), FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
            OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (file == INVALID_HANDLE_VALUE)
            return;
        const std::string bytes = WideToUtf8(text);
        DWORD written = 0;
        if (!bytes.empty())
            WriteFile(file, bytes.data(), static_cast<DWORD>(bytes.size()), &written, nullptr);
        CloseHandle(file);
    } catch (...) {
    }
}

static std::wstring Trim(const std::wstring& value)
{
    size_t first = 0;
    while (first < value.size() && iswspace(value[first]))
        ++first;
    size_t last = value.size();
    while (last > first && iswspace(value[last - 1]))
        --last;
    return value.substr(first, last - first);
}

static std::wstring Lower(const std::wstring& value)
{
    std::wstring result = value;
    std::transform(result.begin(), result.end(), result.begin(), [](wchar_t ch) {
        return static_cast<wchar_t>(towlower(ch));
    });
    return result;
}

static bool ParseInt(const std::string& text, int& result)
{
    if (text.empty())
        return false;
    wchar_t* end = nullptr;
    const std::wstring wide(text.begin(), text.end());
    const long value = wcstol(wide.c_str(), &end, 10);
    if (end == wide.c_str() || *end != L'\0')
        return false;
    result = static_cast<int>(value);
    return true;
}

static bool ParseKeyValue(const std::string& raw, std::string& key, std::string& value)
{
    const size_t separator = raw.find('=');
    if (separator == std::string::npos || separator == 0)
        return false;
    key = raw.substr(0, separator);
    value = raw.substr(separator + 1);
    auto trimAscii = [](std::string& text) {
        size_t first = 0;
        while (first < text.size() && isspace(static_cast<unsigned char>(text[first])))
            ++first;
        size_t last = text.size();
        while (last > first && isspace(static_cast<unsigned char>(text[last - 1])))
            --last;
        text = text.substr(first, last - first);
    };
    trimAscii(key);
    trimAscii(value);
    return true;
}

static Config LoadConfig(const std::wstring& path, int argc, wchar_t** argv)
{
    Config config;
    const std::string raw = ReadUtf8File(path);
    size_t start = 0;
    while (start <= raw.size()) {
        const size_t end = raw.find('\n', start);
        std::string line = raw.substr(start, end == std::string::npos ? std::string::npos : end - start);
        if (!line.empty() && line.back() == '\r')
            line.pop_back();
        if (!line.empty() && line[0] != '#' && line[0] != ';') {
            std::string key;
            std::string value;
            if (ParseKeyValue(line, key, value)) {
                for (auto& ch : key)
                    ch = static_cast<char>(tolower(static_cast<unsigned char>(ch)));
                int number = 0;
                if (key == "rows" && ParseInt(value, number)) config.rows = number;
                else if (key == "columns" && ParseInt(value, number)) config.columns = number;
                else if (key == "defaultouterwidthat96dpi" && ParseInt(value, number)) config.defaultOuterWidthAt96Dpi = number;
                else if (key == "defaultouterheightat96dpi" && ParseInt(value, number)) config.defaultOuterHeightAt96Dpi = number;
            }
        }
        if (end == std::string::npos)
            break;
        start = end + 1;
    }

    for (int index = 1; index + 1 < argc; index += 2) {
        const std::wstring key = Lower(argv[index]);
        int number = 0;
        if (!ParseInt(WideToUtf8(argv[index + 1]), number))
            throw AppError(L"Invalid numeric command-line argument.");
        if (key == L"--rows") config.rows = number;
        else if (key == L"--columns") config.columns = number;
        else if (key == L"--width") config.defaultOuterWidthAt96Dpi = number;
        else if (key == L"--height") config.defaultOuterHeightAt96Dpi = number;
    }

    if (config.rows < 1 || config.rows > 20 ||
        config.columns < 1 || config.columns > 20 ||
        config.defaultOuterWidthAt96Dpi < 1 || config.defaultOuterWidthAt96Dpi > 5000 ||
        config.defaultOuterHeightAt96Dpi < 1 || config.defaultOuterHeightAt96Dpi > 5000)
        throw AppError(L"Configuration values are outside the allowed range.");
    return config;
}

static int RoundHalfAwayFromZero(double value)
{
    return value >= 0 ? static_cast<int>(std::floor(value + 0.5))
                      : static_cast<int>(std::ceil(value - 0.5));
}

static int RoundHalfToEven(double value)
{
    return static_cast<int>(std::nearbyint(value));
}

static std::wstring ExceptionText(HRESULT hr)
{
    wchar_t* buffer = nullptr;
    const DWORD flags = FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS;
    const DWORD length = FormatMessageW(
        flags, nullptr, static_cast<DWORD>(hr), 0, reinterpret_cast<LPWSTR>(&buffer), 0, nullptr);
    std::wstring result = length && buffer ? std::wstring(buffer, length) : L"unknown error";
    if (buffer)
        LocalFree(buffer);
    return result;
}

static std::wstring Win32Error(const wchar_t* action, DWORD error = GetLastError())
{
    return std::wstring(action) + L" failed (" + std::to_wstring(error) + L"): " + ExceptionText(static_cast<HRESULT>(error));
}

template <typename T>
static void Release(T*& pointer)
{
    if (pointer) {
        pointer->Release();
        pointer = nullptr;
    }
}

static std::wstring WindowClass(HWND hwnd)
{
    wchar_t buffer[256]{};
    GetClassNameW(hwnd, buffer, static_cast<int>(std::size(buffer)));
    return buffer;
}

static void EnableDpiAwareness()
{
    HMODULE user32 = GetModuleHandleW(L"user32.dll");
    if (user32) {
        using SetDpiContextFn = BOOL(WINAPI*)(DPI_AWARENESS_CONTEXT);
        auto setContext = reinterpret_cast<SetDpiContextFn>(
            GetProcAddress(user32, "SetProcessDpiAwarenessContext"));
        if (setContext && setContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2))
            return;
    }
    SetProcessDPIAware();
}

static std::wstring WindowTitle(HWND hwnd)
{
    const int length = GetWindowTextLengthW(hwnd);
    std::vector<wchar_t> buffer(static_cast<size_t>(length) + 1);
    GetWindowTextW(hwnd, buffer.data(), static_cast<int>(buffer.size()));
    std::wstring title(buffer.data());
    return title.empty() ? L"(untitled Windows Terminal)" : title;
}

static bool TryParseAutomationId(const wchar_t* raw, long long& id)
{
    if (!raw)
        return false;
    std::wstring value = Trim(raw);
    if (value.size() < 10)
        return false;
    if (towlower(value[0]) != L'w' || towlower(value[1]) != L'i' ||
        towlower(value[2]) != L'n' || towlower(value[3]) != L'd' ||
        towlower(value[4]) != L'o' || towlower(value[5]) != L'w' || value[6] != L':')
        return false;
    size_t position = 7;
    while (position < value.size() && iswspace(value[position]))
        ++position;
    if (position + 2 >= value.size() || value[position] != L'0' ||
        (towlower(value[position + 1]) != L'x'))
        return false;
    position += 2;
    wchar_t* end = nullptr;
    const unsigned long long parsed = wcstoull(value.c_str() + position, &end, 16);
    if (end == value.c_str() + position || *end != L'\0')
        return false;
    id = static_cast<long long>(parsed);
    return id != 0;
}

static bool VariantString(const VARIANT& value, std::wstring& text)
{
    if (value.vt == VT_BSTR && value.bstrVal) {
        text = value.bstrVal;
        return true;
    }
    return false;
}

static bool VariantRect(const VARIANT& value, double& left, double& top, double& right, double& bottom)
{
    if (value.vt != (VT_ARRAY | VT_R8) || !value.parray)
        return false;
    LONG lower = 0;
    LONG upper = 0;
    if (FAILED(SafeArrayGetLBound(value.parray, 1, &lower)) ||
        FAILED(SafeArrayGetUBound(value.parray, 1, &upper)) || upper - lower < 3)
        return false;
    double values[4]{};
    for (LONG index = 0; index < 4; ++index) {
        if (FAILED(SafeArrayGetElement(value.parray, &index, &values[index])))
            return false;
    }
    // UIA's BoundingRectangle property is x, y, width, height.
    left = values[0];
    top = values[1];
    right = values[0] + values[2];
    bottom = values[1] + values[3];
    return true;
}

static HRESULT CachedOrCurrent(
    IUIAutomationElement* element,
    PROPERTYID property,
    VARIANT& value)
{
    HRESULT hr = element->GetCachedPropertyValue(property, &value);
    if (FAILED(hr)) {
        VariantClear(&value);
        hr = element->GetCurrentPropertyValue(property, &value);
    }
    return hr;
}

struct UiaState {
    IUIAutomation* uia = nullptr;
    IUIAutomationElement* root = nullptr;
    IUIAutomationElement* frame = nullptr;
    IUIAutomationElementArray* elements = nullptr;
    IUIAutomationCondition* frameCondition = nullptr;
    IUIAutomationCondition* buttonCondition = nullptr;
    IUIAutomationCacheRequest* cache = nullptr;

    ~UiaState()
    {
        Release(elements);
        Release(frame);
        Release(root);
        Release(cache);
        Release(buttonCondition);
        Release(frameCondition);
        Release(uia);
    }
};

static IUIAutomationCondition* MakeStringCondition(
    IUIAutomation* uia,
    PROPERTYID property,
    const wchar_t* text)
{
    VARIANT value;
    VariantInit(&value);
    value.vt = VT_BSTR;
    value.bstrVal = SysAllocString(text);
    IUIAutomationCondition* condition = nullptr;
    const HRESULT hr = uia->CreatePropertyCondition(property, value, &condition);
    VariantClear(&value);
    if (FAILED(hr))
        throw AppError(L"Could not create a UI Automation condition.");
    return condition;
}

static std::vector<ButtonInfo> GetTaskbarWindowOrder(
    UiaState& state,
    HWND taskbar,
    int taskbarWidth,
    int taskbarHeight,
    const std::unordered_set<long long>& terminalIds)
{
    HRESULT hr = state.uia->ElementFromHandle(taskbar, &state.root);
    if (FAILED(hr) || !state.root)
        throw AppError(L"Could not read the taskbar UI Automation root.");

    state.frameCondition = MakeStringCondition(
        state.uia, UIA_ClassNamePropertyId, L"Taskbar.TaskbarFrameAutomationPeer");
    hr = state.root->FindFirst(TreeScope_Descendants, state.frameCondition, &state.frame);
    if (FAILED(hr))
        throw AppError(L"Could not find the taskbar button container.");

    state.buttonCondition = MakeStringCondition(
        state.uia, UIA_ClassNamePropertyId, L"Taskbar.TaskListButtonAutomationPeer");
    hr = state.uia->CreateCacheRequest(&state.cache);
    if (FAILED(hr))
        throw AppError(L"Could not create a UI Automation cache request.");
    state.cache->AddProperty(UIA_AutomationIdPropertyId);
    state.cache->AddProperty(UIA_BoundingRectanglePropertyId);

    IUIAutomationElement* searchRoot = state.frame ? state.frame : state.root;
    const TreeScope scope = state.frame ? TreeScope_Children : TreeScope_Descendants;
    hr = searchRoot->FindAllBuildCache(scope, state.buttonCondition, state.cache, &state.elements);
    if (FAILED(hr))
        throw AppError(L"Could not enumerate taskbar buttons.");

    int length = 0;
    state.elements->get_Length(&length);
    if (length == 0) {
        Release(state.elements);
        hr = searchRoot->FindAll(scope, state.buttonCondition, &state.elements);
        if (FAILED(hr))
            throw AppError(L"Could not enumerate taskbar buttons without cache.");
        state.elements->get_Length(&length);
    }
    std::vector<ButtonInfo> buttons;
    std::unordered_set<long long> seen;
    for (int index = 0; index < length; ++index) {
        IUIAutomationElement* element = nullptr;
        if (FAILED(state.elements->GetElement(index, &element)) || !element)
            continue;

        VARIANT idValue;
        VariantInit(&idValue);
        std::wstring automationId;
        long long id = 0;
        if (SUCCEEDED(CachedOrCurrent(element, UIA_AutomationIdPropertyId, idValue)) &&
            VariantString(idValue, automationId))
            TryParseAutomationId(automationId.c_str(), id);
        VariantClear(&idValue);
        if (id == 0 || terminalIds.find(id) == terminalIds.end() || seen.find(id) != seen.end()) {
            element->Release();
            continue;
        }

        VARIANT rectValue;
        VariantInit(&rectValue);
        double left = 0.0, top = 0.0, right = 0.0, bottom = 0.0;
        bool hasBounds = false;
        if (SUCCEEDED(CachedOrCurrent(element, UIA_BoundingRectanglePropertyId, rectValue))) {
            hasBounds = VariantRect(rectValue, left, top, right, bottom);
        }
        if (!hasBounds) {
            RECT currentBounds{};
            if (SUCCEEDED(element->get_CurrentBoundingRectangle(&currentBounds))) {
                left = currentBounds.left;
                top = currentBounds.top;
                right = currentBounds.right;
                bottom = currentBounds.bottom;
                hasBounds = right > left && bottom > top;
            }
        }
        if (hasBounds && right > left && bottom > top) {
            buttons.push_back(ButtonInfo{id, left, top});
            seen.insert(id);
        }
        VariantClear(&rectValue);
        element->Release();
    }

    if (taskbarWidth >= taskbarHeight) {
        std::sort(buttons.begin(), buttons.end(), [](const ButtonInfo& a, const ButtonInfo& b) {
            return a.x < b.x || (a.x == b.x && a.y < b.y);
        });
    } else {
        std::sort(buttons.begin(), buttons.end(), [](const ButtonInfo& a, const ButtonInfo& b) {
            return a.y < b.y || (a.y == b.y && a.x < b.x);
        });
    }
    return buttons;
}

struct EnumContext {
    std::vector<TerminalWindow>* windows = nullptr;
};

static BOOL CALLBACK EnumTerminalProc(HWND hwnd, LPARAM parameter)
{
    auto* context = reinterpret_cast<EnumContext*>(parameter);
    if (!IsWindowVisible(hwnd) || WindowClass(hwnd) != L"CASCADIA_HOSTING_WINDOW_CLASS")
        return TRUE;
    TerminalWindow terminal;
    terminal.handle = hwnd;
    terminal.id = static_cast<long long>(reinterpret_cast<intptr_t>(hwnd));
    terminal.title = WindowTitle(hwnd);
    terminal.minimized = IsIconic(hwnd) != FALSE;
    terminal.maximized = IsZoomed(hwnd) != FALSE;
    context->windows->push_back(std::move(terminal));
    return TRUE;
}

static std::vector<TerminalWindow> EnumerateTerminalWindows()
{
    std::vector<TerminalWindow> windows;
    EnumContext context{&windows};
    if (!EnumWindows(EnumTerminalProc, reinterpret_cast<LPARAM>(&context)))
        throw AppError(Win32Error(L"EnumWindows"));
    return windows;
}

static Rect GetWorkArea()
{
    RECT rect{};
    if (!SystemParametersInfoW(SPI_GETWORKAREA, 0, &rect, 0))
        throw AppError(Win32Error(L"SystemParametersInfo(SPI_GETWORKAREA)"));
    return Rect{rect.left, rect.top, rect.right, rect.bottom};
}

static FrameInsets MeasureFrameInsets(const std::vector<TargetPosition>& terminals, double scale)
{
    for (const auto& target : terminals) {
        if (target.window.minimized || target.window.maximized)
            continue;
        RECT outer{};
        RECT frame{};
        if (!GetWindowRect(target.window.handle, &outer))
            continue;
        if (FAILED(DwmGetWindowAttribute(
                target.window.handle, DWMWA_EXTENDED_FRAME_BOUNDS, &frame, sizeof(frame))))
            continue;
        FrameInsets candidate{
            frame.left - outer.left,
            frame.top - outer.top,
            outer.right - frame.right,
            outer.bottom - frame.bottom};
        if (candidate.left >= 0 && candidate.top >= 0 && candidate.right >= 0 && candidate.bottom >= 0)
            return candidate;
    }
    const int margin = RoundHalfAwayFromZero(7.0 * scale);
    return FrameInsets{margin, 0, margin, margin};
}

static std::vector<TargetPosition> BuildPositions(
    const std::vector<TerminalWindow>& terminals,
    const Config& config,
    const Rect& work,
    const FrameInsets& insets,
    int visibleWidth,
    int visibleHeight,
    int effectiveRows)
{
    const int horizontalSlack = work.width() - visibleWidth;
    std::vector<int> columnX(static_cast<size_t>(config.columns));
    for (int column = 0; column < config.columns; ++column) {
        const int offset = config.columns == 1
            ? 0
            : static_cast<int>(std::floor(
                horizontalSlack * static_cast<double>(column) / (config.columns - 1)));
        columnX[static_cast<size_t>(column)] = work.left + offset;
    }

    int lastOverlappingColumn = 0;
    for (int column = 1; column < config.columns; ++column) {
        if (columnX[static_cast<size_t>(column)] < work.left + visibleWidth)
            lastOverlappingColumn = column;
    }

    const int verticalSlack = work.height() - visibleHeight * effectiveRows;
    const int verticalStepCount =
        (config.columns - 1) + ((effectiveRows - 1) * lastOverlappingColumn);
    std::vector<TargetPosition> positions;
    positions.reserve(terminals.size());

    for (size_t index = 0; index < terminals.size(); ++index) {
        const int row = static_cast<int>(index) / config.columns;
        const int column = static_cast<int>(index) % config.columns;
        int verticalOffset = 0;
        if (verticalStepCount > 0) {
            const int verticalStepIndex = row * lastOverlappingColumn + column;
            verticalOffset = RoundHalfToEven(
                verticalSlack * static_cast<double>(verticalStepIndex) / verticalStepCount);
        } else if (effectiveRows > 1) {
            verticalOffset = RoundHalfToEven(
                verticalSlack * static_cast<double>(row) / (effectiveRows - 1));
        }

        const int visibleX = columnX[static_cast<size_t>(column)];
        const int visibleY = work.top + row * visibleHeight + verticalOffset;
        positions.push_back(TargetPosition{
            terminals[index], row, column, visibleX, visibleY,
            visibleWidth, visibleHeight, visibleX - insets.left, visibleY - insets.top});
    }

    for (const auto& target : positions) {
        if (target.visibleX < work.left || target.visibleY < work.top ||
            target.visibleX + target.visibleWidth > work.right ||
            target.visibleY + target.visibleHeight > work.bottom)
            throw AppError(L"The grid cannot keep all visible window bounds inside the work area.");
    }

    for (size_t first = 0; first < positions.size(); ++first) {
        for (size_t second = first + 1; second < positions.size(); ++second) {
            if (positions[first].row == positions[second].row)
                continue;
            const auto& a = positions[first];
            const auto& b = positions[second];
            const bool horizontalOverlap =
                a.visibleX < b.visibleX + b.visibleWidth &&
                a.visibleX + a.visibleWidth > b.visibleX;
            const bool verticalOverlap =
                a.visibleY < b.visibleY + b.visibleHeight &&
                a.visibleY + a.visibleHeight > b.visibleY;
            if (horizontalOverlap && verticalOverlap)
                throw AppError(L"Windows from different rows would overlap.");
        }
    }
    return positions;
}

static void ResetWindowPlacements(
    const std::vector<TargetPosition>& positions,
    const Rect& work,
    int outerWidth,
    int outerHeight)
{
    for (const auto& target : positions) {
        WINDOWPLACEMENT placement{};
        placement.length = sizeof(placement);
        if (!GetWindowPlacement(target.window.handle, &placement))
            throw AppError(Win32Error(L"GetWindowPlacement"));
        placement.rcNormalPosition.left = target.outerX - work.left;
        placement.rcNormalPosition.top = target.outerY - work.top;
        placement.rcNormalPosition.right = placement.rcNormalPosition.left + outerWidth;
        placement.rcNormalPosition.bottom = placement.rcNormalPosition.top + outerHeight;
        placement.showCmd = SW_SHOWNOACTIVATE;
        if (!SetWindowPlacement(target.window.handle, &placement))
            throw AppError(Win32Error(L"SetWindowPlacement"));
    }
}

static void MoveWindows(
    const std::vector<TargetPosition>& positions,
    int outerWidth,
    int outerHeight)
{
    HDWP deferred = BeginDeferWindowPos(static_cast<int>(positions.size()));
    if (!deferred)
        throw AppError(Win32Error(L"BeginDeferWindowPos"));
    for (const auto& target : positions) {
        deferred = DeferWindowPos(
            deferred, target.window.handle, nullptr, target.outerX, target.outerY,
            outerWidth, outerHeight, SWP_NOZORDER | SWP_NOACTIVATE);
        if (!deferred)
            throw AppError(Win32Error(L"DeferWindowPos"));
    }
    if (!EndDeferWindowPos(deferred))
        throw AppError(Win32Error(L"EndDeferWindowPos"));
}

static void SetRoundedCorners(const std::vector<TargetPosition>& positions)
{
    const int preference = DWMWCP_ROUND;
    for (const auto& target : positions)
        DwmSetWindowAttribute(
            target.window.handle, DWMWA_WINDOW_CORNER_PREFERENCE,
            &preference, sizeof(preference));
}

static bool IsLockScreenForeground(HWND foreground)
{
    if (!foreground)
        return false;
    DWORD processId = 0;
    GetWindowThreadProcessId(foreground, &processId);
    HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, processId);
    if (!process)
        return false;
    wchar_t path[1024]{};
    DWORD length = static_cast<DWORD>(std::size(path));
    const bool queried = QueryFullProcessImageNameW(process, 0, path, &length) != FALSE;
    CloseHandle(process);
    if (!queried)
        return false;
    std::wstring name(path, length);
    const size_t slash = name.find_last_of(L"\\/");
    if (slash != std::wstring::npos)
        name = name.substr(slash + 1);
    return Lower(name) == L"lockapp.exe";
}

static bool TryAttachInputQueue(
    HWND anchor,
    DWORD currentThread,
    DWORD& attachedThread,
    bool& attached)
{
    attachedThread = 0;
    attached = false;
    if (!anchor)
        return false;
    DWORD processId = 0;
    const DWORD threadId = GetWindowThreadProcessId(anchor, &processId);
    if (!threadId)
        return false;
    if (threadId == currentThread)
        return true;
    if (!AttachThreadInput(currentThread, threadId, TRUE))
        return false;
    attachedThread = threadId;
    attached = true;
    return true;
}

static bool ForceForegroundWindow(HWND hwnd)
{
    if (SetForegroundWindow(hwnd) && GetForegroundWindow() == hwnd)
        return true;
    keybd_event(VK_MENU, 0, 0, 0);
    const bool result = SetForegroundWindow(hwnd) != FALSE;
    keybd_event(VK_MENU, 0, KEYEVENTF_KEYUP, 0);
    if (result && GetForegroundWindow() == hwnd)
        return true;
    for (int attempt = 0; attempt < 5; ++attempt) {
        Sleep(1);
        if (GetForegroundWindow() == hwnd)
            return true;
    }
    return false;
}

static bool SetStackAndFocus(std::vector<TargetPosition>& positions, HWND taskbar)
{
    if (positions.empty())
        return false;
    const DWORD currentThread = GetCurrentThreadId();
    const HWND foreground = GetForegroundWindow();
    const bool lockScreen = IsLockScreenForeground(foreground);
    DWORD attachedThread = 0;
    bool attached = false;
    bool queueAcquired = TryAttachInputQueue(foreground, currentThread, attachedThread, attached);
    if (!queueAcquired)
        queueAcquired = TryAttachInputQueue(taskbar, currentThread, attachedThread, attached);
    if (!queueAcquired)
        throw AppError(L"Could not attach to the foreground input queue.");

    const UINT flags = SWP_NOSIZE | SWP_NOMOVE | SWP_NOACTIVATE;
    bool result = false;
    try {
        for (const auto& target : positions) {
            const LONG_PTR style = GetWindowLongPtrW(target.window.handle, GWL_EXSTYLE);
            if ((style & WS_EX_TOPMOST) != 0 &&
                !SetWindowPos(target.window.handle, HWND_NOTOPMOST, 0, 0, 0, 0, flags))
                throw AppError(Win32Error(L"SetWindowPos(clear topmost)"));
        }

        HWND focusTarget = positions.back().window.handle;
        if (!SetWindowPos(focusTarget, HWND_TOPMOST, 0, 0, 0, 0, flags) ||
            !SetWindowPos(focusTarget, HWND_NOTOPMOST, 0, 0, 0, 0, flags))
            throw AppError(Win32Error(L"SetWindowPos(raise stack)"));

        HWND upper = focusTarget;
        const UINT chainFlags = SWP_NOSIZE | SWP_NOMOVE | SWP_NOACTIVATE | SWP_NOOWNERZORDER;
        for (int index = static_cast<int>(positions.size()) - 2; index >= 0; --index) {
            const HWND lower = positions[static_cast<size_t>(index)].window.handle;
            if (!SetWindowPos(lower, upper, 0, 0, 0, 0, chainFlags))
                throw AppError(Win32Error(L"SetWindowPos(build stack)"));
            upper = lower;
        }

        if (lockScreen) {
            result = false;
            if (attached && attachedThread != 0)
                AttachThreadInput(currentThread, attachedThread, FALSE);
            return result;
        }

        if (IsIconic(focusTarget) || !IsWindowVisible(focusTarget))
            ShowWindow(focusTarget, SW_RESTORE);
        if (!ForceForegroundWindow(focusTarget))
            throw AppError(L"Could not transfer keyboard focus to the final terminal window.");
        result = true;
    } catch (...) {
        if (attached && attachedThread != 0)
            AttachThreadInput(currentThread, attachedThread, FALSE);
        throw;
    }
    if (attached && attachedThread != 0)
        AttachThreadInput(currentThread, attachedThread, FALSE);
    return result;
}

static void ValidateStack(const std::vector<TargetPosition>& positions)
{
    std::unordered_set<long long> participants;
    for (const auto& target : positions)
        participants.insert(static_cast<long long>(reinterpret_cast<intptr_t>(target.window.handle)));
    std::vector<long long> actualOrder;
    bool seenParticipant = false;
    HWND hwnd = GetTopWindow(nullptr);
    int guard = 0;
    while (hwnd && guard++ < 10000) {
        if (IsWindowVisible(hwnd)) {
            const long long id = static_cast<long long>(reinterpret_cast<intptr_t>(hwnd));
            const LONG_PTR style = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
            const bool topmost = (style & WS_EX_TOPMOST) != 0;
            if (participants.find(id) != participants.end()) {
                actualOrder.push_back(id);
                seenParticipant = true;
                if (topmost)
                    throw AppError(L"A participating window is still permanently topmost.");
            } else if (!seenParticipant && !topmost && WindowClass(hwnd) != L"PseudoConsoleWindow") {
                throw AppError(L"A normal window is still above the arranged stack.");
            }
        }
        hwnd = GetWindow(hwnd, GW_HWNDNEXT);
    }
    if (!seenParticipant)
        throw AppError(L"No participating window was found in the global Z-order.");
    if (actualOrder.size() != positions.size())
        throw AppError(L"The participating-window count is inconsistent.");
    for (size_t index = 0; index < positions.size(); ++index) {
        const long long expected = static_cast<long long>(reinterpret_cast<intptr_t>(
            positions[positions.size() - 1 - index].window.handle));
        if (actualOrder[index] != expected)
            throw AppError(L"The arranged Z-order is incorrect.");
    }
}

class Runner {
public:
    Runner(Config config, std::wstring baseDirectory)
        : config_(config), baseDirectory_(std::move(baseDirectory)), started_(Clock::now())
    {
        wchar_t profilePath[8]{};
        profileEnabled_ = GetEnvironmentVariableW(
            L"ARRANGE_TERMINAL_PROFILE_LOG", profilePath,
            static_cast<DWORD>(std::size(profilePath))) > 0;
    }

    void Run()
    {
        Mark("run-entry");
        HWND taskbar = FindWindowW(L"Shell_TrayWnd", nullptr);
        if (!taskbar)
            throw AppError(L"Could not find the main taskbar.");
        RECT taskbarRect{};
        if (!GetWindowRect(taskbar, &taskbarRect))
            throw AppError(Win32Error(L"GetWindowRect(taskbar)"));
        UINT dpi = 96;
        HMODULE user32 = GetModuleHandleW(L"user32.dll");
        if (user32) {
            using GetDpiFn = UINT(WINAPI*)(HWND);
            auto getDpi = reinterpret_cast<GetDpiFn>(GetProcAddress(user32, "GetDpiForWindow"));
            if (getDpi)
                dpi = getDpi(taskbar);
        }
        if (dpi < 48 || dpi > 960)
            dpi = 96;
        Mark("taskbar-metrics");

        std::vector<TerminalWindow> terminals = EnumerateTerminalWindows();
        Mark("terminal-enumeration");
        std::unordered_map<long long, TerminalWindow> terminalById;
        std::unordered_set<long long> terminalIds;
        for (const auto& terminal : terminals) {
            terminalById.emplace(terminal.id, terminal);
            terminalIds.insert(terminal.id);
        }

        UiaState uia;
        HRESULT hr = CoCreateInstance(
            CLSID_CUIAutomation, nullptr, CLSCTX_INPROC_SERVER,
            IID_PPV_ARGS(&uia.uia));
        if (FAILED(hr) || !uia.uia)
            throw AppError(L"Could not initialize UI Automation.");
        const auto buttons = GetTaskbarWindowOrder(
            uia, taskbar, taskbarRect.right - taskbarRect.left,
            taskbarRect.bottom - taskbarRect.top, terminalIds);
        Mark("taskbar-uia");

        std::vector<TerminalWindow> orderedTerminals;
        for (const auto& button : buttons) {
            const auto found = terminalById.find(button.id);
            if (found != terminalById.end())
                orderedTerminals.push_back(found->second);
        }
        if (orderedTerminals.empty())
            throw AppError(L"No Windows Terminal window matched the taskbar buttons.");

        const double scale = dpi / 96.0;
        const int outerWidth = RoundHalfAwayFromZero(config_.defaultOuterWidthAt96Dpi * scale);
        const int outerHeight = RoundHalfAwayFromZero(config_.defaultOuterHeightAt96Dpi * scale);
        const Rect work = GetWorkArea();
        std::vector<TargetPosition> allTerminals;
        allTerminals.reserve(orderedTerminals.size());
        for (const auto& terminal : orderedTerminals) {
            allTerminals.push_back(TargetPosition{
                terminal, 0, 0, 0, 0, 0, 0, 0, 0});
        }
        const FrameInsets insets = MeasureFrameInsets(allTerminals, scale);
        const int visibleWidth = outerWidth - insets.left - insets.right;
        const int visibleHeight = outerHeight - insets.top - insets.bottom;
        if (visibleWidth <= 0 || visibleHeight <= 0)
            throw AppError(L"The default window size and frame insets are inconsistent.");
        if (visibleWidth > work.width())
            throw AppError(L"The default window width is larger than the work area.");
        if (visibleHeight > work.height())
            throw AppError(L"The default window height is larger than the work area.");
        const int maximumRows = static_cast<int>(work.height() / visibleHeight);
        if (maximumRows < 1)
            throw AppError(L"The default window height is larger than the work area.");
        const int effectiveRows = std::min(config_.rows, maximumRows);
        const int capacity = effectiveRows * config_.columns;
        const int count = std::min<int>(capacity, orderedTerminals.size());
        std::vector<TerminalWindow> selected = orderedTerminals;
        selected.resize(static_cast<size_t>(count));
        std::vector<TargetPosition> positions = BuildPositions(
            selected, config_, work, insets, visibleWidth, visibleHeight, effectiveRows);
        Mark("layout-computed");

        ResetWindowPlacements(positions, work, outerWidth, outerHeight);
        Mark("normal-placement");
        MoveWindows(positions, outerWidth, outerHeight);
        Mark("window-move");
        SetRoundedCorners(positions);
        Mark("rounded-corners");
        const bool focused = SetStackAndFocus(positions, taskbar);
        Mark("zorder-and-focus");
        ValidateStack(positions);
        Mark("validated");

        matched_ = positions.size();
        rows_ = effectiveRows;
        columns_ = config_.columns;
        focusStatus_ = focused ? L"last" : L"deferred(lockscreen)";
    }

    void Mark(const char* name)
    {
        if (!profileEnabled_)
            return;
        const auto elapsed = std::chrono::duration<double, std::milli>(Clock::now() - started_).count();
        marks_.emplace_back(name, elapsed);
    }

    void WriteProfile() const
    {
        wchar_t pathBuffer[32768]{};
        const DWORD length = GetEnvironmentVariableW(
            L"ARRANGE_TERMINAL_PROFILE_LOG", pathBuffer,
            static_cast<DWORD>(std::size(pathBuffer)));
        if (length == 0 || length >= std::size(pathBuffer))
            return;
        std::wstring content;
        for (const auto& mark : marks_)
            content += std::wstring(mark.first, mark.first + strlen(mark.first)) +
                L"," + std::to_wstring(mark.second) + L"\r\n";
        AppendUtf8File(pathBuffer, content);
    }

    void WriteSuccessLog() const
    {
        const double elapsed = std::chrono::duration<double, std::milli>(Clock::now() - started_).count();
        wchar_t date[32]{};
        wchar_t time[32]{};
        GetDateFormatW(LOCALE_INVARIANT, 0, nullptr, L"yyyy-MM-dd", date, static_cast<int>(std::size(date)));
        GetTimeFormatW(LOCALE_INVARIANT, 0, nullptr, L"HH:mm:ss", time, static_cast<int>(std::size(time)));
        std::wstring text =
            L"[" + std::wstring(date) + L" " + std::wstring(time) + L"] completed in " +
            std::to_wstring(static_cast<long long>(elapsed)) + L" ms; matched=" +
            std::to_wstring(matched_) + L"; grid=" + std::to_wstring(rows_) + L"x" +
            std::to_wstring(columns_) + L"; focus=" + focusStatus_ + L"\r\n";
        AppendUtf8File(JoinPath(baseDirectory_, L"ArrangeTerminalWindows.run.log"), text);
    }

    void WriteErrorLog(const std::wstring& message) const
    {
        AppendUtf8File(
            JoinPath(baseDirectory_, L"ArrangeTerminalWindows.error.log"),
            message + L"\r\n\r\n");
    }

private:
    Config config_;
    std::wstring baseDirectory_;
    Clock::time_point started_;
    bool profileEnabled_ = false;
    std::vector<std::pair<const char*, double>> marks_;
    size_t matched_ = 0;
    int rows_ = 0;
    int columns_ = 0;
    std::wstring focusStatus_ = L"unknown";
};

static int RunApplication(HINSTANCE instance, int argc, wchar_t** argv)
{
    (void)instance;
    EnableDpiAwareness();
    const std::wstring baseDirectory = GetExecutableDirectory();
    HANDLE mutex = CreateMutexW(nullptr, FALSE, L"Local\\ArrangeTerminalWindows");
    if (!mutex)
        return 1;
    const DWORD wait = WaitForSingleObject(mutex, 0);
    if (wait != WAIT_OBJECT_0 && wait != WAIT_ABANDONED) {
        CloseHandle(mutex);
        return 0;
    }

    bool comInitialized = false;
    std::unique_ptr<Runner> runner;
    try {
        const HRESULT com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
        if (FAILED(com))
            throw AppError(L"Could not initialize COM.");
        comInitialized = true;
        Config config = LoadConfig(JoinPath(baseDirectory, L"ArrangeTerminalWindows.ini"), argc, argv);
        runner.reset(new Runner(std::move(config), baseDirectory));
        runner->Run();
        runner->Mark("run-complete");
        runner->WriteProfile();
        runner->WriteSuccessLog();
        if (comInitialized)
            CoUninitialize();
        ReleaseMutex(mutex);
        CloseHandle(mutex);
        return 0;
    } catch (const AppError& error) {
        if (runner) {
            runner->Mark("error");
            runner->WriteProfile();
            runner->WriteErrorLog(error.message);
        } else {
            AppendUtf8File(
                JoinPath(baseDirectory, L"ArrangeTerminalWindows.error.log"),
                error.message + L"\r\n\r\n");
        }
    } catch (const std::exception& error) {
        std::wstring message(error.what(), error.what() + strlen(error.what()));
        AppendUtf8File(
            JoinPath(baseDirectory, L"ArrangeTerminalWindows.error.log"),
            message + L"\r\n\r\n");
    } catch (...) {
        AppendUtf8File(
            JoinPath(baseDirectory, L"ArrangeTerminalWindows.error.log"),
            L"Unknown exception.\r\n\r\n");
    }
    if (comInitialized)
        CoUninitialize();
    ReleaseMutex(mutex);
    CloseHandle(mutex);
    return 1;
}

} // namespace arrange

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int)
{
    int argc = 0;
    wchar_t** argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    const int result = arrange::RunApplication(instance, argc, argv);
    if (argv)
        LocalFree(argv);
    return result;
}
