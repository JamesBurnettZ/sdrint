// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
//
// remote-sdr: lends the RTL-SDR dongles of this computer to sdrint on others.
// Runs in a terminal, as a systemd service (packaging/linux/remote-sdr.service)
// or as a Windows service (remote-sdr --install).
#include "device/remote_server.h"
#include "device/rtlsdr_backend.h"

#include <QCommandLineParser>
#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QSettings>
#include <QSysInfo>
#include <QThread>
#include <atomic>
#include <csignal>
#include <cstdio>

#ifdef Q_OS_WIN
#include <windows.h>
#include <winsvc.h>
#endif

using namespace sdrint;

namespace {

std::atomic<bool> g_stop{false};
QFile* g_logFile = nullptr;
QMutex g_logMutex;

void log(const QString& s)
{
    const QMutexLocker lock(&g_logMutex);
    const QByteArray line = QStringLiteral("%1  %2\n").arg(QDateTime::currentDateTime().toString(QStringLiteral("yyyy-MM-dd HH:mm:ss")), s).toUtf8();
    if (g_logFile) {
        g_logFile->write(line);
        g_logFile->flush();
    } else {
        std::fputs(line.constData(), stdout);
        std::fflush(stdout);
    }
}

QString configFolder()
{
#ifdef Q_OS_WIN
    return qEnvironmentVariable("ProgramData", QStringLiteral("C:/ProgramData")) + QStringLiteral("/remote-sdr");
#else
    return QStringLiteral("/etc");
#endif
}
QString defaultConfig() { return configFolder() + QStringLiteral("/remote-sdr.conf"); }

// The file, then what the command line says.
bool readOptions(const QCommandLineParser& p, device::RemoteServer::Options* o, QString* error)
{
    o->name = QSysInfo::machineHostName();
    o->version = QStringLiteral(SDRINT_VERSION);
    const QString file = p.isSet(QStringLiteral("config")) ? p.value(QStringLiteral("config")) : defaultConfig();
    uint port = o->port;
    bool ok = true;
    if (QFileInfo::exists(file)) {
        if (!QFile(file).open(QIODevice::ReadOnly)) {
            *error = QStringLiteral("cannot read %1").arg(file);   // it may hold a password: do not go on without
            return false;
        }
        const QSettings s(file, QSettings::IniFormat);
        auto text = [&s](const char* key) { return s.value(QLatin1String(key)).toStringList().join(QLatin1Char(',')); };
        if (!text("name").isEmpty())
            o->name = text("name");
        o->password = text("password");
        o->address = text("bind");
        if (!text("port").isEmpty())
            port = text("port").toUInt(&ok);
    } else if (p.isSet(QStringLiteral("config"))) {
        *error = QStringLiteral("there is no file %1").arg(file);
        return false;
    }
    if (p.isSet(QStringLiteral("name")))
        o->name = p.value(QStringLiteral("name"));
    if (p.isSet(QStringLiteral("password")))
        o->password = p.value(QStringLiteral("password"));
    if (p.isSet(QStringLiteral("bind")))
        o->address = p.value(QStringLiteral("bind"));
    if (p.isSet(QStringLiteral("port")))
        port = p.value(QStringLiteral("port")).toUInt(&ok);
    if (!ok || port < 1 || port > 65535) {
        *error = QStringLiteral("the port has to be a number from 1 to 65535");
        return false;
    }
    o->port = quint16(port);
    return true;
}

int run(const device::RemoteServer::Options& o)
{
    device::RtlSdrBackend backend;
    device::RemoteServer server(&backend, o, log);
    QString error;
    if (!server.start(&error)) {
        log(error);
        return 1;
    }
    log(QStringLiteral("remote-sdr %1 on %2, port %3").arg(o.version, o.name).arg(server.port()));
    log(QStringLiteral("In sdrint: Dongles, Remote receivers, Add: the name or IP address of this computer%1")
            .arg(server.port() == device::net::kDefaultPort ? QString() : QStringLiteral(" and :%1").arg(server.port())));
    if (o.password.isEmpty())
        log(QStringLiteral("No password is set: every computer that can reach this one can use its dongles."));
    const auto dongles = backend.enumerate();
    for (const device::DongleInfo& d : dongles)
        if (d.supported)
            log(QStringLiteral("Dongle: %1%2").arg(d.displayName(), d.openable ? QString() : QStringLiteral(", cannot be used: ") + d.problem));
    if (dongles.isEmpty())
        log(QStringLiteral("No dongle yet; one that is plugged in later is found too."));
    while (!g_stop.load())
        QThread::msleep(200);
    log(QStringLiteral("stopping"));
    server.stop();
    return 0;
}

#ifdef Q_OS_WIN

const wchar_t kService[] = L"remote-sdr";
SERVICE_STATUS_HANDLE g_status = nullptr;
device::RemoteServer::Options g_options;

void report(DWORD state, DWORD exitCode = NO_ERROR)
{
    SERVICE_STATUS s{};
    s.dwServiceType = SERVICE_WIN32_OWN_PROCESS;
    s.dwCurrentState = state;
    s.dwControlsAccepted = state == SERVICE_RUNNING ? SERVICE_ACCEPT_STOP | SERVICE_ACCEPT_SHUTDOWN : 0;
    s.dwWin32ExitCode = exitCode;
    s.dwWaitHint = state == SERVICE_STOP_PENDING ? 10000 : 0;
    SetServiceStatus(g_status, &s);
}

void WINAPI onControl(DWORD what)
{
    if (what == SERVICE_CONTROL_STOP || what == SERVICE_CONTROL_SHUTDOWN) {
        report(SERVICE_STOP_PENDING);
        g_stop.store(true);
    }
}

void WINAPI serviceMain(DWORD, LPWSTR*)
{
    g_status = RegisterServiceCtrlHandlerW(kService, onControl);
    if (!g_status)
        return;
    report(SERVICE_RUNNING);
    const int r = run(g_options);
    report(SERVICE_STOPPED, r == 0 ? NO_ERROR : ERROR_SERVICE_SPECIFIC_ERROR);
}

BOOL WINAPI onConsole(DWORD)
{
    g_stop.store(true);
    Sleep(5000);   // the program ends meanwhile
    return TRUE;
}

QString windowsError(const char* what)
{
    const DWORD e = GetLastError();
    if (e == ERROR_ACCESS_DENIED)
        return QStringLiteral("%1: access denied. Run this in a terminal opened with \"Run as administrator\".").arg(QLatin1String(what));
    return QStringLiteral("%1: %2").arg(QLatin1String(what), qt_error_string(int(e)));
}

bool firewall(const QString& arguments)
{
    wchar_t system[MAX_PATH] = L"";
    GetSystemDirectoryW(system, MAX_PATH);
    std::wstring cmd = L"\"" + std::wstring(system) + L"\\netsh.exe\" advfirewall firewall " + arguments.toStdWString();
    STARTUPINFOW si{};
    si.cb = sizeof si;
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi))
        return false;
    WaitForSingleObject(pi.hProcess, 30000);
    DWORD code = 1;
    GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return code == 0;
}

void stopService(SC_HANDLE s)
{
    SERVICE_STATUS st{};
    ControlService(s, SERVICE_CONTROL_STOP, &st);
    for (int i = 0; i < 50 && QueryServiceStatus(s, &st) && st.dwCurrentState != SERVICE_STOPPED; ++i)
        Sleep(200);
}

// Copies the program to Program Files, writes its settings and starts it as a
// service with few rights (LocalService), now and whenever Windows starts.
int install(const device::RemoteServer::Options& o)
{
    SC_HANDLE m = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CREATE_SERVICE);
    if (!m) {
        log(windowsError("Installing the service"));
        return 1;
    }
    SC_HANDLE s = OpenServiceW(m, kService, SERVICE_ALL_ACCESS);
    if (s)
        stopService(s);   // an update
    const QString folder = qEnvironmentVariable("ProgramFiles", QStringLiteral("C:/Program Files")) + QStringLiteral("/remote-sdr");
    const QString exe = QDir::toNativeSeparators(folder + QStringLiteral("/remote-sdr.exe"));
    const QString self = QDir::toNativeSeparators(QCoreApplication::applicationFilePath());
    QDir().mkpath(folder);
    if (self.compare(exe, Qt::CaseInsensitive) != 0
        && !CopyFileW(reinterpret_cast<LPCWSTR>(self.utf16()), reinterpret_cast<LPCWSTR>(exe.utf16()), FALSE)) {
        log(windowsError("Copying the program"));
        return 1;
    }
    QDir().mkpath(configFolder());
    {
        QSettings c(defaultConfig(), QSettings::IniFormat);
        c.setValue(QStringLiteral("name"), o.name);
        c.setValue(QStringLiteral("password"), o.password);
        c.setValue(QStringLiteral("bind"), o.address);
        c.setValue(QStringLiteral("port"), o.port);
        c.sync();
        if (c.status() != QSettings::NoError) {
            log(QStringLiteral("Cannot write %1").arg(defaultConfig()));
            return 1;
        }
    }
    if (!s) {
        const QString command = QStringLiteral("\"%1\" --service").arg(exe);
        s = CreateServiceW(m, kService, L"remote-sdr", SERVICE_ALL_ACCESS, SERVICE_WIN32_OWN_PROCESS, SERVICE_AUTO_START, SERVICE_ERROR_NORMAL,
                           reinterpret_cast<LPCWSTR>(command.utf16()), nullptr, nullptr, nullptr, L"NT AUTHORITY\\LocalService", nullptr);
        if (!s) {
            log(windowsError("Installing the service"));
            return 1;
        }
        wchar_t text[] = L"Lends the RTL-SDR dongles of this computer to sdrint on other computers.";
        SERVICE_DESCRIPTIONW d{text};
        ChangeServiceConfig2W(s, SERVICE_CONFIG_DESCRIPTION, &d);
    }
    firewall(QStringLiteral("delete rule name=\"remote-sdr\""));
    if (!firewall(QStringLiteral("add rule name=\"remote-sdr\" dir=in action=allow protocol=TCP localport=%1 program=\"%2\" profile=private,domain").arg(o.port).arg(exe)))
        log(QStringLiteral("The Windows firewall could not be told to let sdrint in on port %1: allow it there yourself.").arg(o.port));
    if (!StartServiceW(s, 0, nullptr)) {
        log(windowsError("Starting the service"));
        return 1;
    }
    CloseServiceHandle(s);
    CloseServiceHandle(m);
    log(QStringLiteral("remote-sdr is installed as a service and runs from now on, also after a restart of Windows."));
    log(QStringLiteral("Connect sdrint to %1, port %2. The firewall lets it in on private networks.").arg(o.name).arg(o.port));
    log(QStringLiteral("Settings: %1   Log: %2").arg(QDir::toNativeSeparators(defaultConfig()), QDir::toNativeSeparators(configFolder() + QStringLiteral("/remote-sdr.log"))));
    if (o.password.isEmpty())
        log(QStringLiteral("No password is set: every computer that can reach this one can use its dongles."));
    return 0;
}

int uninstall()
{
    SC_HANDLE m = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT);
    SC_HANDLE s = m ? OpenServiceW(m, kService, SERVICE_STOP | SERVICE_QUERY_STATUS | DELETE) : nullptr;
    if (!s) {
        log(windowsError("Removing the service"));
        return 1;
    }
    stopService(s);
    if (!DeleteService(s)) {
        log(windowsError("Removing the service"));
        return 1;
    }
    firewall(QStringLiteral("delete rule name=\"remote-sdr\""));
    log(QStringLiteral("The service is gone. The program and its settings are still in Program Files\\remote-sdr and %1.")
            .arg(QDir::toNativeSeparators(configFolder())));
    return 0;
}

#else

void onSignal(int) { g_stop.store(true); }

#endif

} // namespace

int main(int argc, char** argv)
{
    QCoreApplication app(argc, argv);
    QCoreApplication::setApplicationName(QStringLiteral("remote-sdr"));
    QCoreApplication::setApplicationVersion(QStringLiteral(SDRINT_VERSION));
    QCommandLineParser p;
    p.setApplicationDescription(QStringLiteral("Lends the RTL-SDR dongles of this computer to sdrint on other computers."));
    p.addHelpOption();
    p.addVersionOption();
    p.addOptions({{QStringLiteral("port"), QStringLiteral("Port to listen on (default: %1).").arg(device::net::kDefaultPort), QStringLiteral("port")},
                  {QStringLiteral("password"), QStringLiteral("Password sdrint has to give (better put in the settings file: others on this computer can see the command line)."), QStringLiteral("text")},
                  {QStringLiteral("bind"), QStringLiteral("Listen on this address only."), QStringLiteral("address")},
                  {QStringLiteral("name"), QStringLiteral("What sdrint calls this computer."), QStringLiteral("name")},
                  {QStringLiteral("config"), QStringLiteral("Settings file: lines like port=, password=, bind=, name= (default: %1).").arg(QDir::toNativeSeparators(defaultConfig())), QStringLiteral("file")}});
#ifdef Q_OS_WIN
    p.addOptions({{QStringLiteral("install"), QStringLiteral("Install as a Windows service with these options, and start it (as administrator).")},
                  {QStringLiteral("uninstall"), QStringLiteral("Remove the Windows service (as administrator).")}});
    QCommandLineOption service(QStringLiteral("service"), QStringLiteral("Started by Windows."));
    service.setFlags(QCommandLineOption::HiddenFromHelp);
    p.addOption(service);
#endif
    p.process(app);

    device::RemoteServer::Options o;
    QString error;
#ifdef Q_OS_WIN
    QFile logFile(configFolder() + QStringLiteral("/remote-sdr.log"));
    if (p.isSet(service) && logFile.open(QIODevice::WriteOnly | QIODevice::Truncate))
        g_logFile = &logFile;
    if (p.isSet(QStringLiteral("uninstall")))
        return uninstall();
#endif
    if (!readOptions(p, &o, &error)) {
        log(error);
        return 1;
    }
#ifdef Q_OS_WIN
    if (p.isSet(QStringLiteral("install")))
        return install(o);
    if (p.isSet(service)) {
        g_options = o;
        wchar_t name[] = L"remote-sdr";
        SERVICE_TABLE_ENTRYW table[] = {{name, serviceMain}, {nullptr, nullptr}};
        return StartServiceCtrlDispatcherW(table) ? 0 : 1;
    }
    SetConsoleCtrlHandler(onConsole, TRUE);
#else
    std::signal(SIGINT, onSignal);
    std::signal(SIGTERM, onSignal);
    std::signal(SIGPIPE, SIG_IGN);
#endif
    return run(o);
}
