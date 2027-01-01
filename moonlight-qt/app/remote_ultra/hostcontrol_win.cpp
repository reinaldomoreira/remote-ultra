#include <QtGlobal>

#ifdef Q_OS_WIN32

#include "hostcontrol.h"
#include "brand.h"
#include "product.h"

#include <QDir>
#include <QFileInfo>
#include <QSettings>

#include <qt_windows.h>
#include <shellapi.h>
#include <shlobj.h>

#include <vector>

#define STOCK_SERVICE "SunshineService"
// It waits for both services and the installation of the driver, and if something fails for their way back
#define HELPER_TIMEOUT_MS (15 * 60 * 1000)

static const wchar_t* wide(const QString& text)
{
    return reinterpret_cast<const wchar_t*>(text.utf16());
}

static QString programFiles()
{
    // Not the environment variable, which the user can change
    PWSTR path = nullptr;
    const QString found = SUCCEEDED(SHGetKnownFolderPath(FOLDERID_ProgramFiles, 0, nullptr, &path)) ?
                QString::fromWCharArray(path) : QString();
    CoTaskMemFree(path);
    return found;
}

// The folder of the host, where only an administrator can change something. Empty without one
static QString hostFolder()
{
    const QSettings service("HKEY_LOCAL_MACHINE\\SYSTEM\\CurrentControlSet\\Services\\" + Brand::value("windowsService"),
                            QSettings::NativeFormat);
    return Product::findWindowsHost(service.value("ImagePath").toString(), programFiles());
}

static QString helper()
{
    const QString folder = hostFolder();
    const QString path = folder + "/tools/remote_ultra_host.exe";
    return !folder.isEmpty() && QFileInfo(path).isFile() ? QDir::toNativeSeparators(path) : QString();
}

struct Service
{
    DWORD start = SERVICE_DISABLED;
    bool running = false;
};

// As if disabled when it doesn't exist
static Service query(const QString& name)
{
    Service found;
    const SC_HANDLE manager = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT);
    const SC_HANDLE service = manager ? OpenServiceW(manager, wide(name), SERVICE_QUERY_CONFIG | SERVICE_QUERY_STATUS) : nullptr;
    if (service) {
        SERVICE_STATUS status;
        found.running = QueryServiceStatus(service, &status) && status.dwCurrentState == SERVICE_RUNNING;

        DWORD size = 0;
        QueryServiceConfigW(service, nullptr, 0, &size);
        std::vector<BYTE> buffer(size);
        const auto config = reinterpret_cast<QUERY_SERVICE_CONFIGW*>(buffer.data());
        if (size && QueryServiceConfigW(service, config, size, &size)) {
            found.start = config->dwStartType;
        }
        CloseServiceHandle(service);
    }
    if (manager) {
        CloseServiceHandle(manager);
    }
    return found;
}

// Windows asks for an administrator first
static HostControl::Result runHelper(const QString& arguments)
{
    const QString program = helper();
    if (program.isEmpty()) {
        return HostControl::Result::Failed;
    }
    const QString folder = QDir::toNativeSeparators(QFileInfo(program).path());

    const HRESULT com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    SHELLEXECUTEINFOW info = {};
    info.cbSize = sizeof(info);
    info.fMask = SEE_MASK_NOCLOSEPROCESS | SEE_MASK_NOASYNC | SEE_MASK_FLAG_NO_UI;
    info.lpVerb = L"runas";
    info.lpFile = wide(program);
    info.lpParameters = wide(arguments);
    info.lpDirectory = wide(folder);
    info.nShow = SW_HIDE;
    const bool started = ShellExecuteExW(&info) && info.hProcess;
    const DWORD error = started ? ERROR_SUCCESS : GetLastError();
    if (SUCCEEDED(com)) {
        CoUninitialize();
    }
    if (!started) {
        return error == ERROR_CANCELLED ? HostControl::Result::Cancelled : HostControl::Result::Failed;
    }

    DWORD code = STILL_ACTIVE;
    const bool ended = WaitForSingleObject(info.hProcess, HELPER_TIMEOUT_MS) == WAIT_OBJECT_0 && GetExitCodeProcess(info.hProcess, &code);
    CloseHandle(info.hProcess);
    return ended ? HostControl::helperResult(code) : HostControl::Result::Failed;
}

HostControl::Status HostControl::status()
{
    if (helper().isEmpty()) {
        return {};
    }
    const Service service = query(Brand::value("windowsService"));
    return { service.start == SERVICE_AUTO_START ? HostToggle::State::On : HostToggle::State::Off, service.running };
}

bool HostControl::isStockActive()
{
    const Service stock = query(STOCK_SERVICE);
    return stock.running || stock.start != SERVICE_DISABLED;
}

QString HostControl::dataDir()
{
    const QString folder = hostFolder();
    return folder.isEmpty() ? folder : folder + "/config";
}

HostControl::Result HostControl::turnOn(bool replaceStock, const QByteArray& keyHash)
{
    return runHelper(QString("on ") + (replaceStock ? "--replace-stock " : "") + "--key-hash " + QString::fromLatin1(keyHash));
}

HostControl::Result HostControl::turnOff()
{
    return runHelper("off");
}

HostControl::Result HostControl::allow(const QByteArray& keyHash)
{
    return runHelper("allow --key-hash " + QString::fromLatin1(keyHash));
}

#endif
