#include "folder_dialog.h"

#include "shared/util/log.h"

#include <windows.h>
#include <shobjidl.h>

#include <string>

namespace hb::tools::mapedit
{

namespace
{

// COM lives only for the duration of a dialog call. CoInitializeEx may report that the
// calling thread was already initialized; we only balance with CoUninitialize when WE
// performed an initialization that needs balancing.
struct com_scope
{
	bool initialized_here = false;

	com_scope()
	{
		const HRESULT result = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
		// S_OK / S_FALSE: we own a matching uninitialize. RPC_E_CHANGED_MODE: a different mode
		// was already set on this thread - leave it alone, do not uninitialize.
		initialized_here = result == S_OK || result == S_FALSE;
	}

	~com_scope()
	{
		if (initialized_here) CoUninitialize();
	}

	com_scope(const com_scope&) = delete;
	com_scope& operator=(const com_scope&) = delete;
};

std::wstring widen(const std::string& text)
{
	if (text.empty()) return std::wstring();
	const int needed = MultiByteToWideChar(CP_UTF8, 0, text.c_str(),
	                                       static_cast<int>(text.size()), nullptr, 0);
	std::wstring wide(static_cast<std::size_t>(needed), L'\0');
	MultiByteToWideChar(CP_UTF8, 0, text.c_str(), static_cast<int>(text.size()), wide.data(), needed);
	return wide;
}

// Pulls the filesystem path out of a chosen shell item.
std::optional<std::filesystem::path> path_from_item(IShellItem* item)
{
	PWSTR raw_path = nullptr;
	const HRESULT result = item->GetDisplayName(SIGDN_FILESYSPATH, &raw_path);
	if (FAILED(result) || raw_path == nullptr) return std::nullopt;
	std::filesystem::path path(raw_path);
	CoTaskMemFree(raw_path);
	return path;
}

} // namespace

std::optional<std::filesystem::path> pick_folder(const std::string& title)
{
	const com_scope com;

	IFileOpenDialog* dialog = nullptr;
	HRESULT result = CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER,
	                                  IID_PPV_ARGS(&dialog));
	if (FAILED(result) || dialog == nullptr)
	{
		log::error("folder dialog: CoCreateInstance failed ({:#x})", static_cast<std::uint32_t>(result));
		return std::nullopt;
	}

	FILEOPENDIALOGOPTIONS options = 0;
	dialog->GetOptions(&options);
	dialog->SetOptions(options | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM | FOS_PATHMUSTEXIST);
	const std::wstring wide_title = widen(title);
	dialog->SetTitle(wide_title.c_str());

	std::optional<std::filesystem::path> chosen;
	result = dialog->Show(nullptr);
	if (SUCCEEDED(result))
	{
		IShellItem* item = nullptr;
		if (SUCCEEDED(dialog->GetResult(&item)) && item != nullptr)
		{
			chosen = path_from_item(item);
			item->Release();
		}
	}
	dialog->Release();
	return chosen;
}

std::optional<std::filesystem::path> pick_save_file(const std::string& title,
                                                    const std::string& default_name)
{
	const com_scope com;

	IFileSaveDialog* dialog = nullptr;
	HRESULT result = CoCreateInstance(CLSID_FileSaveDialog, nullptr, CLSCTX_INPROC_SERVER,
	                                  IID_PPV_ARGS(&dialog));
	if (FAILED(result) || dialog == nullptr)
	{
		log::error("save dialog: CoCreateInstance failed ({:#x})", static_cast<std::uint32_t>(result));
		return std::nullopt;
	}

	FILEOPENDIALOGOPTIONS options = 0;
	dialog->GetOptions(&options);
	dialog->SetOptions(options | FOS_FORCEFILESYSTEM | FOS_OVERWRITEPROMPT);
	const std::wstring wide_title = widen(title);
	dialog->SetTitle(wide_title.c_str());
	const std::wstring wide_name = widen(default_name);
	dialog->SetFileName(wide_name.c_str());

	const COMDLG_FILTERSPEC filter[] = {{L"Helbreath map", L"*.map"}, {L"All files", L"*.*"}};
	dialog->SetFileTypes(2, filter);
	dialog->SetDefaultExtension(L"map");

	std::optional<std::filesystem::path> chosen;
	result = dialog->Show(nullptr);
	if (SUCCEEDED(result))
	{
		IShellItem* item = nullptr;
		if (SUCCEEDED(dialog->GetResult(&item)) && item != nullptr)
		{
			chosen = path_from_item(item);
			item->Release();
		}
	}
	dialog->Release();
	return chosen;
}

} // namespace hb::tools::mapedit
