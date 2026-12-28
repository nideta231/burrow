// User preferences, stored as key = value lines in ~/.config/burrow/settings.conf.
#pragma once

#include <string>

namespace app {

struct Settings {
    std::string theme = "system";  // system | dark | light
    std::string accent = "amber";
    std::string view = "details";  // details | grid | compact
    std::string sort = "name";     // a column id: name | size | modified | kind | ext | created...
    // Details view: "id:width,..." in display order, width 0 = automatic; empty = the default columns.
    std::string columns, columnsSearch, columnsTrash;
    bool sortDesc = false;
    bool foldersFirst = true;
    bool showHidden = false;
    bool singleClick = false;      // open with one click (like KDE's old default)
    bool confirmTrash = false;     // Trash is undoable, so no prompt by default
    bool showPreview = true;
    bool showSidebar = true;
    bool thumbnails = true;
    bool searchHideHidden = true;  // search results skip dot-files unless asked
    bool restoreTabs = true;
    float zoom = 1.0f;             // icon/row size factor (Ctrl+wheel)
    float textScale = 1.0f;
    float sidebarWidth = 228;      // dp
    float previewWidth = 300;      // dp
    std::string lastTabs;          // "\x1f"-separated paths of the open tabs
    std::string recentSearches;    // "\x1f"-separated

    void load();
    void save() const;
    static std::string file();
};

}  // namespace app
