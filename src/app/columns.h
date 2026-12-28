// The columns of the details view: which ones are shown, their order and width, and what a cell says.
// Folders, search results and the Trash each keep their own layout (settings.conf).
#pragma once

#include <string>
#include <vector>

#include "app/state.h"

namespace app {

enum class Col { Name, Location, Size, Modified, Kind, Ext, Created, Accessed, Permissions, Owner, Group };

struct ColDef {
    Col col;
    const char* id;     // settings.conf, and the sort key
    const char* label;
    float width;        // dp; 0 = shares the space the others leave
    bool right;         // right-aligned
    bool descFirst;     // the first click sorts newest / biggest first
};
const std::vector<ColDef>& colDefs();
const ColDef& colDef(Col c);
const char* colLabel(const Pane& p, Col c);

struct ColSpec {
    Col col;
    float width;  // dp; 0 = automatic
};
std::vector<ColSpec> columnSpecs(const App& a, const Pane& p);
void setColumnSpecs(App& a, const Pane& p, const std::vector<ColSpec>& v);  // saves
void resetColumns(App& a, const Pane& p);
bool columnsCustomised(const App& a, const Pane& p);
bool colAvailable(const Pane& p, Col c);  // the Trash does not know owners and permissions

struct ColBox {
    Col col;
    float x0, x1;
};
struct Cols {
    std::vector<ColBox> boxes;
    float right = 0;        // end of the last column
    bool overflow = false;  // wider than the pane: scrolls sideways
    const ColBox* find(Col c) const;
};
Cols layoutColumns(const App& a, const Pane& p, float x0, float x1);

std::string cellText(const App& a, const Pane& p, const Item& it, Col c);
int compareCells(const Item& x, const Item& y, const std::string& id);  // -1, 0, 1
bool needsStat(const App& a, const Pane& p);  // search results come without owner, permissions...

}  // namespace app
