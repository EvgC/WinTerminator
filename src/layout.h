// Дерево панелей: только геометрия, без Windows API.
#pragma once
#include <memory>
#include <vector>

struct PaneRect {
    int left = 0, top = 0, right = 0, bottom = 0;
    int width() const { return right - left; }
    int height() const { return bottom - top; }
    bool contains(int x_pos, int y_pos) const {
        return x_pos >= left && x_pos < right && y_pos >= top && y_pos < bottom;
    }
};

enum class SplitKind { kTopBottom, kLeftRight };
enum class Direction { kLeft, kRight, kUp, kDown };

struct LayoutNode {
    int pane_id = 0;                      // 0 у узла деления
    SplitKind kind = SplitKind::kLeftRight;
    double ratio = 0.5;                   // доля первого потомка
    LayoutNode* parent = nullptr;
    std::unique_ptr<LayoutNode> first, second;
    PaneRect rect;
    bool is_leaf() const { return !first; }
};

class Layout {
public:
    void set_metrics(int min_width, int min_height, int divider);
    void set_root(int pane_id);
    void arrange(const PaneRect& area);

    // false, если панель слишком мала для деления.
    bool split(int pane_id, SplitKind kind, int new_pane_id);
    // Возвращает панель, которой передать фокус (0, если панелей не осталось).
    int close(int pane_id);

    int neighbour(int pane_id, Direction direction) const;
    bool move_divider_by_key(int pane_id, Direction direction, int delta);
    LayoutNode* divider_at(int x_pos, int y_pos, int tolerance) const;
    void drag_divider(LayoutNode* node, int x_pos, int y_pos);

    std::vector<int> pane_ids() const;
    PaneRect rect_of(int pane_id) const;
    int pane_at(int x_pos, int y_pos) const;

private:
    LayoutNode* find(LayoutNode* node, int pane_id) const;
    void arrange_node(LayoutNode* node, const PaneRect& area);
    int minimum(const LayoutNode* node, SplitKind axis) const;
    void set_divider(LayoutNode* node, int first_size);

    std::unique_ptr<LayoutNode> root_;
    PaneRect area_;
    int min_width_ = 80, min_height_ = 50, divider_ = 4;
};
