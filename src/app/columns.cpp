#include "app/columns.h"

#include <grp.h>
#include <pwd.h>

#include <algorithm>
#include <cstdlib>
#include <ctime>
#include <map>

#include "fs/dir.h"
#include "fs/fmt.h"
#include "fs/mime.h"
#include "ui/theme.h"

namespace app {

namespace fsx = burrow::fs;
using ui::D;

namespace {
constexpr float kGap = 16, kPad = 14;  // dp

const char* defaults(const Pane& p) {
    if (p.search.active || p.path == kTrashUri) return "name:0,location:0,size:82,modified:132";
    return "name:0,size:82,modified:132,kind:110";
}
const std::string& stored(const App& a, const Pane& p) {
    return p.search.active ? a.settings.columnsSearch : p.path == kTrashUri ? a.settings.columnsTrash : a.settings.columns;
}
std::string& stored(App& a, const Pane& p) {
    return p.search.active ? a.settings.columnsSearch : p.path == kTrashUri ? a.settings.columnsTrash : a.settings.columns;
}

std::vector<ColSpec> parse(const std::string& s, const Pane& p) {
    std::vector<ColSpec> v;
    for (size_t at = 0; at < s.size();) {
        size_t end = std::min(s.find(',', at), s.size());
        std::string part = s.substr(at, end - at);
        at = end + 1;
        size_t colon = part.find(':');
        std::string id = part.substr(0, colon);
        float w = colon == std::string::npos ? 0 : float(std::atof(part.c_str() + colon + 1));
        for (auto& d : colDefs())
            if (id == d.id && colAvailable(p, d.col) &&
                std::none_of(v.begin(), v.end(), [&](const ColSpec& c) { return c.col == d.col; }))
                v.push_back({d.col, w > 0 ? std::clamp(w, 40.0f, 2000.0f) : d.width});
    }
    if (std::none_of(v.begin(), v.end(), [](const ColSpec& c) { return c.col == Col::Name; })) v.insert(v.begin(), {Col::Name, 0});
    return v;
}

std::string userName(uint32_t id) {
    static std::map<uint32_t, std::string> cache;
    auto it = cache.find(id);
    if (it != cache.end()) return it->second;
    passwd* pw = getpwuid(id);
    return cache[id] = pw ? pw->pw_name : std::to_string(id);
}
std::string groupName(uint32_t id) {
    static std::map<uint32_t, std::string> cache;
    auto it = cache.find(id);
    if (it != cache.end()) return it->second;
    group* g = getgrgid(id);
    return cache[id] = g ? g->gr_name : std::to_string(id);
}
}  // namespace

const std::vector<ColDef>& colDefs() {
    static const std::vector<ColDef> d = {{Col::Name, "name", "Name", 0, false, false},
                                          {Col::Location, "location", "Location", 0, false, false},
                                          {Col::Size, "size", "Size", 82, true, true},
                                          {Col::Modified, "modified", "Modified", 132, false, true},
                                          {Col::Kind, "kind", "Type", 110, false, false},
                                          {Col::Ext, "ext", "Extension", 80, false, false},
                                          {Col::Created, "created", "Created", 132, false, true},
                                          {Col::Accessed, "accessed", "Accessed", 132, false, true},
                                          {Col::Permissions, "permissions", "Permissions", 96, false, false},
                                          {Col::Owner, "owner", "Owner", 90, false, false},
                                          {Col::Group, "group", "Group", 90, false, false}};
    return d;
}

const ColDef& colDef(Col c) { return colDefs()[size_t(c)]; }

const char* colLabel(const Pane& p, Col c) {
    if (p.path == kTrashUri && !p.search.active) {
        if (c == Col::Modified) return "Deleted";
        if (c == Col::Location) return "Was in";
    }
    return colDef(c).label;
}

bool colAvailable(const Pane& p, Col c) {
    if (p.search.active) return true;
    if (p.path == kTrashUri) return c <= Col::Ext;
    return c != Col::Location;  // everything in a folder is in that folder
}

std::vector<ColSpec> columnSpecs(const App& a, const Pane& p) {
    const std::string& s = stored(a, p);
    return parse(s.empty() ? defaults(p) : s, p);
}

bool columnsCustomised(const App& a, const Pane& p) { return !stored(a, p).empty(); }

void setColumnSpecs(App& a, const Pane& p, const std::vector<ColSpec>& v) {
    std::string s;
    for (auto& c : v) s += (s.empty() ? "" : ",") + std::string(colDef(c.col).id) + ":" + std::to_string(int(c.width + 0.5f));
    stored(a, p) = s;
}

void resetColumns(App& a, const Pane& p) {
    stored(a, p).clear();
    a.settings.save();
}

const ColBox* Cols::find(Col c) const {
    for (auto& b : boxes)
        if (b.col == c) return &b;
    return nullptr;
}

Cols layoutColumns(const App& a, const Pane& p, float x0, float x1) {
    std::vector<ColSpec> v = columnSpecs(a, p);
    float avail = x1 - x0 - D(kPad * 2);
    auto fixed = [&] {
        float w = v.empty() ? 0 : D(kGap) * float(v.size() - 1);
        for (auto& c : v) w += D(c.width);
        return w;
    };
    // Until you arrange the columns yourself, a narrow pane drops the ones on the right.
    if (!columnsCustomised(a, p)) {
        auto room = [&] {
            float need = 0;
            for (auto& c : v)
                if (c.width <= 0) need += D(c.col == Col::Name ? 200 : 130);
            return fixed() + need <= avail;
        };
        while (v.size() > 1 && !room()) v.pop_back();
    }
    // Automatic columns share what is left: the name gets the larger part.
    float left = avail - fixed(), weights = 0;
    for (auto& c : v)
        if (c.width <= 0) weights += c.col == Col::Name ? 0.55f : 0.45f;
    Cols out;
    float x = x0 + D(kPad);
    for (auto& c : v) {
        float w = D(c.width);
        if (c.width <= 0) w = std::max(D(c.col == Col::Name ? 160 : 110), left * (c.col == Col::Name ? 0.55f : 0.45f) / weights);
        out.boxes.push_back({c.col, x, x + w});
        x += w + D(kGap);
    }
    out.right = x - D(kGap);
    out.overflow = out.right > x1 - D(kPad) + 1;
    return out;
}

std::string cellText(const App& a, const Pane& p, const Item& it, Col c) {
    auto date = [&](int64_t t) -> std::string {
        if (t <= 0) return "";
        return a.selftest ? fsx::formatDateLong(t).substr(0, 10) : fsx::formatDate(t, int64_t(std::time(nullptr)));
    };
    switch (c) {
        case Col::Name: return it.name;
        case Col::Location: return fsx::tildePath(it.folder, a.home);
        case Col::Size:
            if (it.dir) return it.children < 0 ? "" : fsx::plural(uint64_t(it.children), "item", "items");
            return fsx::formatBytes(it.size);
        case Col::Modified: return date(it.mtime);
        case Col::Kind: {
            if (it.dir) return "Folder";
            if (it.link && it.broken) return "Broken link";
            std::string k = fsx::kindLabel(it.kind);
            if (it.ext.empty() || it.kind == fsx::FileKind::Folder) return k;
            std::string e = it.ext;
            for (char& ch : e) ch = char(std::toupper((unsigned char)ch));
            if (it.kind == fsx::FileKind::Other) return e + " file";
            return e + " " + (k == "PDF" ? "document" : k);
        }
        case Col::Ext: return it.ext;
        case Col::Created: return date(it.btime);
        case Col::Accessed: return date(it.atime);
        case Col::Permissions: return it.mode ? fsx::permissionString(it.mode) : "";
        case Col::Owner: return it.mode ? userName(it.uid) : "";
        case Col::Group: return it.mode ? groupName(it.gid) : "";
    }
    return "";
}

int compareCells(const Item& x, const Item& y, const std::string& id) {
    auto num = [](auto l, auto r) { return l < r ? -1 : l > r ? 1 : 0; };
    auto str = [](const std::string& l, const std::string& r) {
        int c = l.compare(r);
        return c < 0 ? -1 : c > 0 ? 1 : 0;
    };
    if (id == "size") return x.dir && y.dir ? num(x.children, y.children) : num(x.size, y.size);
    if (id == "modified") return num(x.mtime, y.mtime);
    if (id == "created") return num(x.btime, y.btime);
    if (id == "accessed") return num(x.atime, y.atime);
    if (id == "kind" || id == "ext") return str(x.ext, y.ext);
    if (id == "location") return fsx::naturalCompare(x.folder, y.folder);
    if (id == "permissions") return num(x.mode & 07777, y.mode & 07777);
    if (id == "owner") return str(userName(x.uid), userName(y.uid));
    if (id == "group") return str(groupName(x.gid), groupName(y.gid));
    return fsx::naturalCompare(x.name, y.name);
}

bool needsStat(const App& a, const Pane& p) {
    for (auto& c : columnSpecs(a, p))
        if (c.col >= Col::Created) return true;
    return false;
}

}  // namespace app
