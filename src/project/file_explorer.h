// file_explorer.h — панель с деревом файлов (SysTreeView32).
#pragma once

#include <windows.h>
#include <commctrl.h>
#include <shlobj.h>
#include <filesystem>
#include <functional>
#include <string>
#include <vector>

namespace Giga::Project {

class FileExplorer {
public:
    using OpenFileFn = std::function<bool(const std::filesystem::path&)>;

    FileExplorer(HWND parent, HINSTANCE inst, OpenFileFn onOpen);
    ~FileExplorer();

    HWND Handle() const noexcept { return tree_; }
    bool SetRoot(const std::filesystem::path& root);
    void SetVisible(bool visible);
    bool IsVisible() const noexcept { return visible_; }
    int ItemCount() const;
    bool Focus();
    bool IsFocused() const;
    HTREEITEM FirstFileItem() const;

    // Доставка уведомлений дерева от родительского окна (Application::WndProc).
    LRESULT HandleNotify(NMHDR* nm);

private:
    static LRESULT CALLBACK SubclassProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam,
                                        DWORD_PTR uIdSubclass, DWORD_PTR dwRefData);
    LRESULT HandleMsg(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);

    void Init();
    void CreateImageList();
    void PopulateChildren(HTREEITEM parentItem, const std::filesystem::path& dir);
    HTREEITEM FindDirectFile(HTREEITEM parent);
    bool HandleDoubleClick(NMHDR* nm);
    void OpenItem(HTREEITEM item);

    HWND parent_ = nullptr;
    HINSTANCE inst_ = nullptr;
    HWND tree_ = nullptr;
    HIMAGELIST imageList_ = nullptr;
    OpenFileFn onOpen_;
    std::filesystem::path root_;
    bool visible_ = false;

    // Индекс элемента в items_ == lParam дерева; индекс 0 — корень.
    std::vector<std::filesystem::path> items_;
    // Флаги «уже раскрыт/заполнен» по индексу.
    std::vector<bool> expanded_;

    int folderImage_ = -1;
    int fileImage_ = -1;
    HTREEITEM rootItem_ = nullptr;
    HTREEITEM firstFile_ = nullptr;
};

} // namespace Giga::Project
