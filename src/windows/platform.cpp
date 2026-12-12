#include "platform.h"
#include "songfile.h"

#include <QObject>
#include <QDir>
#include <windows.h>
#include <shobjidl.h>
#include <wrl/client.h>

namespace tf::platform {
namespace {
using Microsoft::WRL::ComPtr;
using Answer = std::function<void(const QString &)>;

class Picker final : public QObject, public FilePicker {
public:
    explicit Picker(Answer onError) : onError(std::move(onError)) {}
    void openFile(const QString &title, Answer done) override { show(title, {}, {}, Open, done); }
    void openSound(const QString &title, Answer done) override { show(title, {}, {}, Sound, done); }
    void saveFile(const QString &title, const QString &name, const QString &folder, Answer done) override {
        show(title, name, folder, Save, done);
    }
    void pickFolder(const QString &title, const QString &folder, Answer done) override {
        show(title, {}, folder, Folder, done);
    }

private:
    enum Kind { Open, Sound, Save, Folder };
    void show(const QString &title, const QString &name, const QString &folder, Kind kind, const Answer &done) {
        // The Sampler can ask while handling a frame under the session
        // lock. Enter the modal shell dialog on the window thread later.
        QMetaObject::invokeMethod(this, [this, title, name, folder, kind, done] {
            HRESULT init = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
            QString path;
            HRESULT hr = init;
            if (SUCCEEDED(init)) {
                hr = pick(title, name, folder, kind, path);
                CoUninitialize();
            }
            if (FAILED(hr) && hr != HRESULT_FROM_WIN32(ERROR_CANCELLED))
                onError(QStringLiteral("Windows file dialog failed (0x%1)").arg(ULONG(hr), 8, 16, QLatin1Char('0')));
            done(path);
        }, Qt::QueuedConnection);
    }
    HRESULT pick(const QString &title, const QString &name, const QString &folder, Kind kind, QString &path) {
        ComPtr<IFileDialog> dialog;
        HRESULT hr = CoCreateInstance(kind == Save ? CLSID_FileSaveDialog : CLSID_FileOpenDialog,
                                      nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dialog));
        if (FAILED(hr)) return hr;
        FILEOPENDIALOGOPTIONS options{};
        hr = dialog->GetOptions(&options);
        if (SUCCEEDED(hr)) hr = dialog->SetOptions(options | FOS_FORCEFILESYSTEM | (kind == Folder ? FOS_PICKFOLDERS : 0));
        if (FAILED(hr)) return hr;
        const COMDLG_FILTERSPEC songs[] = {{L"Tenfold songs", L"*.tenfold"}};
        const COMDLG_FILTERSPEC sounds[] = {{L"Audio files", L"*.wav;*.mp3;*.flac;*.ogg;*.m4a;*.aif;*.aiff"},
                                             {L"All files", L"*.*"}};
        if (kind == Sound) dialog->SetFileTypes(2, sounds);
        if (kind == Open || kind == Save) dialog->SetFileTypes(1, songs);
        if (kind == Save) {
            dialog->SetDefaultExtension(L"tenfold");
            dialog->SetFileName(name.toStdWString().c_str());
        }
        if (!folder.isEmpty()) {
            ComPtr<IShellItem> dir;
            if (SUCCEEDED(SHCreateItemFromParsingName(QDir::toNativeSeparators(folder).toStdWString().c_str(), nullptr, IID_PPV_ARGS(&dir))))
                dialog->SetFolder(dir.Get());
        }
        dialog->SetTitle(title.toStdWString().c_str());
        hr = dialog->Show(GetActiveWindow());
        ComPtr<IShellItem> result;
        if (SUCCEEDED(hr)) hr = dialog->GetResult(&result);
        PWSTR chosen = nullptr;
        if (SUCCEEDED(hr)) hr = result->GetDisplayName(SIGDN_FILESYSPATH, &chosen);
        if (chosen) path = QDir::fromNativeSeparators(QString::fromWCharArray(chosen));
        CoTaskMemFree(chosen);
        return hr;
    }
    Answer onError;
};
}

std::unique_ptr<FilePicker> filePicker(Answer onError) { return std::make_unique<Picker>(std::move(onError)); }
bool canInstallPadRule() { return false; }
bool installPadRule(std::string *) { return false; }
bool needsAccessibilityPermission() { return false; }
void openAccessibilitySettings() {}
int runSystemCommand(int, char **) { return -1; }
}
