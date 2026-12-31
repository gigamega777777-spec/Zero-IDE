// file_explorer.cpp — реализация дерева файлов (TVM_INSERTITEM + SysTreeView32).
#include "file_explorer.h"

#include "core/log.h"

#include <commctrl.h>

#include <algorithm>
#include <cwchar>
#include <cwctype>

namespace Giga::Project {

namespace {

constexpr int kRootIndex = 0;

int ItemData(HWND tree, HTREEITEM item)
{
    TVITEMW tvi = {};
    tvi.mask = TVIF_PARAM;
    tvi.hItem = item;
    if (!TreeView_GetItem(tree, &tvi)) return -1;
    return static_cast<int>(tvi.lParam);
}

// Вставка элемента в дерево. Возвращает HTREEITEM или nullptr.
// TVM_INSERTITEM ожидает TV_INSERTSTRUCT в lParam, а не TVITEM (частая
// ошибка, из-за которой дерево остаётся пустым при «валидных» параметрах).
// Если индекс иконки невалиден (например, список иконок пуст), повторяем
// вставку без иконки: пустой список иконок не должен ломать дерево.
HTREEITEM InsertItem(HWND tree, HTREEITEM parent, const std::wstring& text, int lParam, int image)
{
    TV_INSERTSTRUCTW isa = {};
    isa.hParent = parent;
    isa.hInsertAfter = TVI_LAST;

    auto send = [&](int img, bool withImage) {
        TVITEMW tvi = {};
        tvi.mask = TVIF_TEXT | TVIF_PARAM;
        if (withImage) {
            tvi.mask |= TVIF_IMAGE;
            tvi.iImage = img;
        }
        tvi.pszText = const_cast<wchar_t*>(text.c_str());
        tvi.cchTextMax = static_cast<int>(std::wcslen(text.c_str()));
        tvi.lParam = static_cast<LPARAM>(lParam);
        isa.item = tvi;
        return reinterpret_cast<HTREEITEM>(
            ::SendMessageW(tree, TVM_INSERTITEM, reinterpret_cast<WPARAM>(parent),
                           reinterpret_cast<LPARAM>(&isa)));
    };

    HTREEITEM item = send(image, true);
    if (item == nullptr && image != -1) {
        item = send(-1, true);
    }
    if (item == nullptr) {
        // Иногда контроль отвергает TVIF_IMAGE (пустой/невалидный ImageList),
        // но принимает элемент без маски иконки.
        item = send(0, false);
    }
    return item;
}

} // namespace

FileExplorer::FileExplorer(HWND parent, HINSTANCE inst, OpenFileFn onOpen)
    : parent_(parent)
    , inst_(inst)
    , onOpen_(std::move(onOpen))
{
    Init();
}

FileExplorer::~FileExplorer()
{
    // Сначала уничтожаем дерево (оно использует imageList_), затем сам список.
    if (tree_ != nullptr) {
        ::DestroyWindow(tree_);
        tree_ = nullptr;
    }
    if (imageList_ != nullptr) {
        ::ImageList_Destroy(imageList_);
        imageList_ = nullptr;
    }
}

bool FileExplorer::SetRoot(const std::filesystem::path& root)
{
    if (tree_ == nullptr) return false;
    root_ = root;
    std::error_code ec;
    root_ = std::filesystem::absolute(root_, ec);
    items_.clear();
    expanded_.clear();
    firstFile_ = nullptr;
    TreeView_DeleteAllItems(tree_);

    items_.push_back(root_);
    expanded_.push_back(false);
    const std::wstring rootText =
        root_.filename().empty() ? root_.wstring() : root_.filename().wstring();
    Diag::LogLine(L"explorer: SetRoot start root=%s tree=%llu folderIcon=%d",
                  root_.c_str(),
                  static_cast<unsigned long long>(reinterpret_cast<ULONG_PTR>(tree_)),
                  folderImage_);
    HTREEITEM rootItem = InsertItem(tree_, TVI_ROOT, rootText, kRootIndex, folderImage_);
    if (rootItem == nullptr) {
        // Индекс иконки мог быть невалидным (пустой ImageList) — повторяем без иконки.
        rootItem = InsertItem(tree_, TVI_ROOT, rootText, kRootIndex, -1);
    }
    if (rootItem == nullptr) {
        // На части версий/common controls корень вставляется с NULL-родителем.
        rootItem = InsertItem(tree_, nullptr, rootText, kRootIndex, -1);
    }
    if (rootItem == nullptr) {
        Diag::LogLine(L"explorer: root insert failed entries=%d count=%d style=0x%08lx existingRoot=%llu",
                      static_cast<int>(items_.size()), ItemCount(),
                      ::GetWindowLongPtrW(tree_, GWL_STYLE),
                      static_cast<unsigned long long>(
                          reinterpret_cast<ULONG_PTR>(TreeView_GetRoot(tree_))));
        return false;
    }
    rootItem_ = rootItem;
    PopulateChildren(rootItem, root_);
    TreeView_Expand(tree_, rootItem, TVE_EXPAND);
    firstFile_ = FindDirectFile(rootItem_);
    Diag::LogLine(L"explorer: root=%s rootItem=%llu entries=%d count=%d firstFile=%llu",
                  root_.c_str(),
                  static_cast<unsigned long long>(reinterpret_cast<ULONG_PTR>(rootItem)),
                  static_cast<int>(items_.size()), ItemCount(),
                  static_cast<unsigned long long>(reinterpret_cast<ULONG_PTR>(firstFile_)));
    return true;
}

void FileExplorer::Init()
{
    INITCOMMONCONTROLSEX icc = {};
    icc.dwSize = sizeof(icc);
    icc.dwICC = ICC_TREEVIEW_CLASSES;
    ::InitCommonControlsEx(&icc);

    tree_ = ::CreateWindowExW(
        0, L"SysTreeView32", L"",
        WS_CHILD | WS_VISIBLE | WS_BORDER | WS_VSCROLL | WS_HSCROLL |
            WS_CLIPSIBLINGS | TVS_HASBUTTONS | TVS_LINESATROOT |
            TVS_SHOWSELALWAYS | TVS_TRACKSELECT,
        0, 0, 0, 0,
        parent_, nullptr, inst_, this);
    if (tree_ == nullptr) return;

    // Уведомления дерева (NM_DBLCLK и т.п.) оно отправляет родителю
    // (mainWnd_), а Application::WndProc прокидывает их в
    // FileExplorer::HandleNotify. Подкласс дерева не нужен: он перехватывал
    // TVM_INSERTITEM и через DefWindowProc не всегда доставлял управляющие
    // сообщения самому контролу, из-за чего дерево оставалось пустым.
    ::SendMessageW(tree_, WM_SETFONT, reinterpret_cast<WPARAM>(::GetStockObject(DEFAULT_GUI_FONT)), 0);
    ::SendMessageW(tree_, TVM_SETEXTENDEDSTYLE, TVS_EX_DOUBLEBUFFER, TVS_EX_DOUBLEBUFFER);

    CreateImageList();
}

void FileExplorer::CreateImageList()
{
    if (tree_ == nullptr) return;

    // Создаём список изображений 16x16 с поддержкой альфа-канала.
    imageList_ = ::ImageList_Create(16, 16, ILC_COLOR32 | ILC_MASK, 2, 2);
    if (imageList_ == nullptr) {
        Diag::LogLine(L"explorer: ImageList_Create failed");
        return;
    }

    // Индексы иконок: -1 означает «без иконки». Пустой/неудачный список
    // иконок не должен делать TVM_INSERTITEM неуспешным.
    folderImage_ = -1;
    fileImage_ = -1;

    // Иконка папки.
    SHFILEINFOW sfi = {};
    if (::SHGetFileInfoW(L"C:\\", FILE_ATTRIBUTE_DIRECTORY, &sfi, sizeof(sfi),
                         SHGFI_ICON | SHGFI_SMALLICON | SHGFI_USEFILEATTRIBUTES)) {
        folderImage_ = ::ImageList_AddIcon(imageList_, sfi.hIcon);
        ::DestroyIcon(sfi.hIcon);
    }

    // Иконка файла.
    sfi = {};
    if (::SHGetFileInfoW(L"C:\\example.txt", FILE_ATTRIBUTE_NORMAL, &sfi, sizeof(sfi),
                         SHGFI_ICON | SHGFI_SMALLICON | SHGFI_USEFILEATTRIBUTES)) {
        fileImage_ = ::ImageList_AddIcon(imageList_, sfi.hIcon);
        ::DestroyIcon(sfi.hIcon);
    }

    // Подвязываем список к дереву (TVSIL_STATE для иконок состояний).
    ::SendMessageW(tree_, TVM_SETIMAGELIST, static_cast<WPARAM>(TVSIL_NORMAL),
                   reinterpret_cast<LPARAM>(imageList_));
    Diag::LogLine(L"explorer: images list=%llu folder=%d file=%d",
                  static_cast<unsigned long long>(reinterpret_cast<ULONG_PTR>(imageList_)),
                  folderImage_, fileImage_);
}

LRESULT CALLBACK FileExplorer::HandleMsg(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    switch (msg) {
    case WM_NOTIFY: {
        auto* nm = reinterpret_cast<NMHDR*>(lParam);
        if (HandleDoubleClick(nm)) return TRUE;
        // Прочие уведомления дерева обрабатывает сам контрол; здесь ничего
        // не делаем (DefWindowProc для WM_NOTIFY не нужен).
        return 0;
    }
    case WM_SIZE:
        ::MoveWindow(hwnd, 0, 0, LOWORD(lParam), HIWORD(lParam), TRUE);
        return 0;
    default:
        break;
    }
    return ::DefWindowProcW(hwnd, msg, wParam, lParam);
}

LRESULT FileExplorer::HandleNotify(NMHDR* nm)
{
    if (nm == nullptr) return 0;
    // HandleMsg ожидает WM_NOTIFY с NMHDR в lParam (как подкласс получал бы),
    // поэтому передаём именно WM_NOTIFY, а не код уведомления.
    return HandleMsg(nm->hwndFrom, WM_NOTIFY, 0, reinterpret_cast<LPARAM>(nm));
}

bool FileExplorer::HandleDoubleClick(NMHDR* nm)
{
    if (nm->code != NM_DBLCLK) return false;

    Diag::LogLine(L"explorer: NM_DBLCLK from=%llu",
                  static_cast<unsigned long long>(reinterpret_cast<ULONG_PTR>(nm->hwndFrom)));

    // Намеренно используем hit-test по позиции курсора: NMITEMACTIVATE не
    // содержит HTREEITEM в переносимом виде, а дерево само знает, под каким
    // курсором был двойной клик. Уведомление приходит от Application::WndProc
    // (дерево отправляет его родителю), см. FileExplorer::HandleNotify.
    POINT pt = {};
    ::GetCursorPos(&pt);
    ::ScreenToClient(tree_, &pt);

    TVHITTESTINFO hti = {};
    hti.pt = pt;
    TreeView_HitTest(tree_, &hti);
    if (hti.hItem == nullptr) {
        RECT tc = {};
        ::GetClientRect(tree_, &tc);
        Diag::LogLine(L"explorer: dblclick hit none pt=%ld,%ld client=%ld,%ld",
                      pt.x, pt.y, tc.right, tc.bottom);
        return false;
    }

    const int idx = ItemData(tree_, hti.hItem);
    if (idx < 0 || idx >= static_cast<int>(items_.size())) {
        Diag::LogLine(L"explorer: dblclick item idx=%d out of range", idx);
        return false;
    }

    std::error_code ec;
    const bool isDir = std::filesystem::is_directory(items_[idx], ec);
    Diag::LogLine(L"explorer: dblclick item=%llu idx=%d path=%s dir=%d",
                  static_cast<unsigned long long>(reinterpret_cast<ULONG_PTR>(hti.hItem)),
                  idx, items_[idx].c_str(), isDir ? 1 : 0);
    if (isDir) return false; // папку раскрывает/сворачивает само дерево

    return OpenItem(hti.hItem);
}

HTREEITEM FileExplorer::FindDirectFile(HTREEITEM parent)
{
    if (tree_ == nullptr) return nullptr;
    std::error_code ec;
    for (HTREEITEM item = TreeView_GetChild(tree_, parent);
         item != nullptr;
         item = TreeView_GetNextItem(tree_, item, TVGN_NEXT)) {
        const int idx = ItemData(tree_, item);
        if (idx >= 0 && idx < static_cast<int>(items_.size()) &&
            !std::filesystem::is_directory(items_[idx], ec)) {
            return item;
        }
    }
    return nullptr;
}

int FileExplorer::ItemCount() const
{
    if (tree_ == nullptr) return 0;
    return static_cast<int>(::SendMessageW(tree_, TVM_GETCOUNT, 0, 0));
}

HTREEITEM FileExplorer::FirstFileItem() const
{
    return firstFile_;
}

bool FileExplorer::Focus()
{
    if (tree_ == nullptr || !::IsWindow(tree_) || !::IsWindowVisible(tree_)) {
        return false;
    }
    ::SetForegroundWindow(parent_);
    ::SetFocus(tree_);
    return ::GetFocus() == tree_;
}

bool FileExplorer::IsFocused() const
{
    return tree_ != nullptr && ::GetFocus() == tree_;
}

void FileExplorer::PopulateChildren(HTREEITEM parentItem, const std::filesystem::path& dir)
{
    std::error_code ec;
    if (!std::filesystem::is_directory(dir, ec)) return;

    std::vector<std::filesystem::directory_entry> entries;
    for (auto& e : std::filesystem::directory_iterator(dir, ec)) {
        entries.push_back(e);
    }
    std::sort(entries.begin(), entries.end(), [](const auto& a, const auto& b) {
        std::error_code ea, eb;
        bool ad = std::filesystem::is_directory(a.path(), ea);
        bool bd = std::filesystem::is_directory(b.path(), eb);
        if (ad != bd) return ad; // папки первыми
        return a.path().filename().wstring() < b.path().filename().wstring();
    });

    for (auto& e : entries) {
        std::error_code ec2;
        bool isDir = std::filesystem::is_directory(e.path(), ec2);
        int idx = static_cast<int>(items_.size());
        items_.push_back(e.path());
        expanded_.push_back(false);

        HTREEITEM it = InsertItem(tree_, parentItem, e.path().filename().wstring(), idx,
                                  isDir ? folderImage_ : fileImage_);
        if (it == nullptr) {
            items_.pop_back();
            expanded_.pop_back();
            continue;
        }
        if (isDir) {
            PopulateChildren(it, e.path()); // лениво? — рекурсивно (MVP)
        }
    }
}

bool FileExplorer::OpenItem(HTREEITEM item)
{
    if (item == nullptr) return false;
    const int idx = ItemData(tree_, item);
    if (idx < 0 || idx >= static_cast<int>(items_.size())) {
        Diag::LogLine(L"explorer: open item idx=%d out of range", idx);
        return false;
    }
    std::error_code ec;
    const bool isDir = std::filesystem::is_directory(items_[idx], ec);
    if (isDir) return false;
    const bool opened = onOpen_ ? onOpen_(items_[idx]) : false;
    Diag::LogLine(L"explorer: open path=%s opened=%d", items_[idx].c_str(),
                  opened ? 1 : 0);
    return opened;
}

void FileExplorer::SetVisible(bool visible)
{
    visible_ = visible;
    if (tree_ != nullptr) {
        ::ShowWindow(tree_, visible ? SW_SHOW : SW_HIDE);
    }
    Diag::LogLine(L"explorer: setVisible=%d items=%d hwnd=%llu",
                  visible ? 1 : 0, ItemCount(),
                  static_cast<unsigned long long>(reinterpret_cast<ULONG_PTR>(tree_)));
}

} // namespace Giga::Project
