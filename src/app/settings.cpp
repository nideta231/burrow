#include "app/settings.h"

#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <map>

#include "index/engine.h"

namespace app {

std::string Settings::file() { return burrow::configDir() + "/settings.conf"; }

namespace {
bool asBool(const std::string& v) { return v == "1" || v == "true" || v == "yes"; }
std::string esc(const std::string& s) {
    std::string o;
    for (char c : s) {
        if (c == '\n') o += "\\n";
        else if (c == '\\') o += "\\\\";
        else o.push_back(c);
    }
    return o;
}
std::string unesc(const std::string& s) {
    std::string o;
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '\\' && i + 1 < s.size()) {
            char n = s[++i];
            o.push_back(n == 'n' ? '\n' : n);
        } else {
            o.push_back(s[i]);
        }
    }
    return o;
}
}  // namespace

void Settings::load() {
    std::ifstream in(file());
    std::string line;
    std::map<std::string, std::string> kv;
    while (std::getline(in, line)) {
        size_t eq = line.find(" = ");
        if (eq == std::string::npos || line[0] == '#') continue;
        kv[line.substr(0, eq)] = unesc(line.substr(eq + 3));
    }
    auto get = [&](const char* k, std::string& v) {
        if (kv.count(k)) v = kv[k];
    };
    auto getb = [&](const char* k, bool& v) {
        if (kv.count(k)) v = asBool(kv[k]);
    };
    auto getf = [&](const char* k, float& v, float lo, float hi) {
        if (kv.count(k)) {
            float x = float(std::atof(kv[k].c_str()));
            if (x >= lo && x <= hi) v = x;
        }
    };
    get("theme", theme);
    get("accent", accent);
    get("view", view);
    get("sort", sort);
    getb("sort_desc", sortDesc);
    get("columns", columns);
    get("columns_search", columnsSearch);
    get("columns_trash", columnsTrash);
    getb("folders_first", foldersFirst);
    getb("show_hidden", showHidden);
    getb("single_click", singleClick);
    getb("confirm_trash", confirmTrash);
    getb("show_preview", showPreview);
    getb("show_sidebar", showSidebar);
    getb("thumbnails", thumbnails);
    getb("search_hide_hidden", searchHideHidden);
    getb("restore_tabs", restoreTabs);
    getf("zoom", zoom, 0.6f, 2.5f);
    getf("text_scale", textScale, 0.8f, 1.6f);
    getf("sidebar_width", sidebarWidth, 160, 420);
    getf("preview_width", previewWidth, 220, 560);
    get("last_tabs", lastTabs);
    get("recent_searches", recentSearches);
}

void Settings::save() const {
    std::string tmp = file() + ".tmp";
    std::ofstream o(tmp);
    o << "# Burrow settings (edited by the app; safe to edit while it is closed)\n";
    auto b = [](bool v) { return v ? "true" : "false"; };
    o << "theme = " << theme << "\n"
      << "accent = " << accent << "\n"
      << "view = " << view << "\n"
      << "sort = " << sort << "\n"
      << "sort_desc = " << b(sortDesc) << "\n"
      << "columns = " << columns << "\n"
      << "columns_search = " << columnsSearch << "\n"
      << "columns_trash = " << columnsTrash << "\n"
      << "folders_first = " << b(foldersFirst) << "\n"
      << "show_hidden = " << b(showHidden) << "\n"
      << "single_click = " << b(singleClick) << "\n"
      << "confirm_trash = " << b(confirmTrash) << "\n"
      << "show_preview = " << b(showPreview) << "\n"
      << "show_sidebar = " << b(showSidebar) << "\n"
      << "thumbnails = " << b(thumbnails) << "\n"
      << "search_hide_hidden = " << b(searchHideHidden) << "\n"
      << "restore_tabs = " << b(restoreTabs) << "\n"
      << "zoom = " << zoom << "\n"
      << "text_scale = " << textScale << "\n"
      << "sidebar_width = " << sidebarWidth << "\n"
      << "preview_width = " << previewWidth << "\n"
      << "last_tabs = " << esc(lastTabs) << "\n"
      << "recent_searches = " << esc(recentSearches) << "\n";
    o.close();
    if (o) std::rename(tmp.c_str(), file().c_str());
}

}  // namespace app
