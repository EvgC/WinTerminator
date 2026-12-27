// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 WinTerminator authors
#include "layout.h"

#include <algorithm>
#include <cmath>
#include <functional>
#include <set>
#include <sstream>

void Layout::set_metrics(int min_width, int min_height, int divider) {
    min_width_ = min_width;
    min_height_ = min_height;
    divider_ = divider;
}

void Layout::set_root(int pane_id) {
    root_ = std::make_unique<LayoutNode>();
    root_->pane_id = pane_id;
}

void Layout::arrange(const PaneRect& area) {
    area_ = area;
    if (root_) arrange_node(root_.get(), area);
}

int Layout::minimum(const LayoutNode* node, SplitKind axis) const {
    if (node->is_leaf()) return axis == SplitKind::kLeftRight ? min_width_ : min_height_;
    int first_min = minimum(node->first.get(), axis);
    int second_min = minimum(node->second.get(), axis);
    return node->kind == axis ? first_min + divider_ + second_min : std::max(first_min, second_min);
}

void Layout::arrange_node(LayoutNode* node, const PaneRect& area) {
    node->rect = area;
    if (node->is_leaf()) return;
    bool horizontal = node->kind == SplitKind::kLeftRight;
    int available = std::max(0, (horizontal ? area.width() : area.height()) - divider_);
    int first_size = static_cast<int>(std::lround(available * node->ratio));
    int first_min = minimum(node->first.get(), node->kind);
    int second_min = minimum(node->second.get(), node->kind);
    // If both do not fit, keep the ratio: the window is simply too small.
    if (first_min + second_min <= available)
        first_size = std::clamp(first_size, first_min, available - second_min);
    PaneRect first_rect = area, second_rect = area;
    if (horizontal) {
        first_rect.right = area.left + first_size;
        second_rect.left = std::min(area.right, first_rect.right + divider_);
    } else {
        first_rect.bottom = area.top + first_size;
        second_rect.top = std::min(area.bottom, first_rect.bottom + divider_);
    }
    arrange_node(node->first.get(), first_rect);
    arrange_node(node->second.get(), second_rect);
}

LayoutNode* Layout::find(LayoutNode* node, int pane_id) const {
    if (!node) return nullptr;
    if (node->is_leaf()) return node->pane_id == pane_id ? node : nullptr;
    LayoutNode* found = find(node->first.get(), pane_id);
    return found ? found : find(node->second.get(), pane_id);
}

bool Layout::split(int pane_id, SplitKind kind, int new_pane_id) {
    LayoutNode* node = find(root_.get(), pane_id);
    if (!node) return false;
    int size = kind == SplitKind::kLeftRight ? node->rect.width() : node->rect.height();
    int required = 2 * (kind == SplitKind::kLeftRight ? min_width_ : min_height_) + divider_;
    if (size < required) return false;
    node->first = std::make_unique<LayoutNode>();
    node->second = std::make_unique<LayoutNode>();
    node->first->pane_id = pane_id;
    node->second->pane_id = new_pane_id;
    node->first->parent = node->second->parent = node;
    node->pane_id = 0;
    node->kind = kind;
    node->ratio = 0.5;
    arrange(area_);
    return true;
}

int Layout::close(int pane_id) {
    LayoutNode* node = find(root_.get(), pane_id);
    if (!node) return 0;
    LayoutNode* parent = node->parent;
    if (!parent) {
        root_.reset();
        return 0;
    }
    bool was_first = parent->first.get() == node;
    std::unique_ptr<LayoutNode> survivor = std::move(was_first ? parent->second : parent->first);
    // The leaf of the surviving subtree nearest to the closed pane.
    LayoutNode* focus = survivor.get();
    while (!focus->is_leaf()) focus = was_first ? focus->first.get() : focus->second.get();
    int focus_id = focus->pane_id;

    LayoutNode* grandparent = parent->parent;
    survivor->parent = grandparent;
    if (!grandparent) root_ = std::move(survivor);
    else if (grandparent->first.get() == parent) grandparent->first = std::move(survivor);
    else grandparent->second = std::move(survivor);
    arrange(area_);
    return focus_id;
}

std::vector<int> Layout::pane_ids() const {
    std::vector<int> ids;
    std::function<void(const LayoutNode*)> visit = [&](const LayoutNode* node) {
        if (!node) return;
        if (node->is_leaf()) ids.push_back(node->pane_id);
        visit(node->first.get());
        visit(node->second.get());
    };
    visit(root_.get());
    return ids;
}

std::string Layout::serialize() const {
    std::function<std::string(const LayoutNode*)> write = [&](const LayoutNode* node) -> std::string {
        if (node->is_leaf()) return "P " + std::to_string(node->pane_id);
        return std::string(node->kind == SplitKind::kLeftRight ? "H " : "V ") +
               std::to_string(std::lround(node->ratio * 1000000)) + " " + write(node->first.get()) + " " +
               write(node->second.get());
    };
    return root_ ? write(root_.get()) : std::string();
}

bool Layout::deserialize(const std::string& text) {
    constexpr int kMaxDepth = 64;
    std::istringstream input(text);
    std::set<int> used_ids;
    std::function<std::unique_ptr<LayoutNode>(int)> read = [&](int depth) -> std::unique_ptr<LayoutNode> {
        std::string type;
        long number = 0;
        if (depth > kMaxDepth || !(input >> type >> number)) return nullptr;
        auto node = std::make_unique<LayoutNode>();
        if (type == "P") {
            if (number <= 0 || number > 1000000000 || !used_ids.insert(static_cast<int>(number)).second) return nullptr;
            node->pane_id = static_cast<int>(number);
            return node;
        }
        if ((type != "H" && type != "V") || number < 0 || number > 1000000) return nullptr;
        node->kind = type == "H" ? SplitKind::kLeftRight : SplitKind::kTopBottom;
        node->ratio = number / 1000000.0;
        auto first = read(depth + 1);
        auto second = first ? read(depth + 1) : nullptr;
        if (!second) return nullptr;
        first->parent = second->parent = node.get();
        node->first = std::move(first);
        node->second = std::move(second);
        return node;
    };
    std::unique_ptr<LayoutNode> loaded = read(0);
    std::string rest;
    if (!loaded || input >> rest) return false;
    root_ = std::move(loaded);
    return true;
}

PaneRect Layout::rect_of(int pane_id) const {
    LayoutNode* node = find(root_.get(), pane_id);
    return node ? node->rect : PaneRect{};
}

int Layout::pane_at(int x_pos, int y_pos) const {
    for (int pane_id : pane_ids())
        if (rect_of(pane_id).contains(x_pos, y_pos)) return pane_id;
    return 0;
}

int Layout::neighbour(int pane_id, Direction direction) const {
    PaneRect origin = rect_of(pane_id);
    int center_x = (origin.left + origin.right) / 2;
    int center_y = (origin.top + origin.bottom) / 2;
    int best_id = 0, best_gap = 0, best_offset = 0;
    for (int candidate_id : pane_ids()) {
        if (candidate_id == pane_id) continue;
        PaneRect other = rect_of(candidate_id);
        bool sideways = direction == Direction::kLeft || direction == Direction::kRight;
        int gap = 0;
        switch (direction) {
            case Direction::kLeft: gap = origin.left - other.right; break;
            case Direction::kRight: gap = other.left - origin.right; break;
            case Direction::kUp: gap = origin.top - other.bottom; break;
            case Direction::kDown: gap = other.top - origin.bottom; break;
        }
        if (gap < 0) continue;
        int overlap = sideways
            ? std::min(origin.bottom, other.bottom) - std::max(origin.top, other.top)
            : std::min(origin.right, other.right) - std::max(origin.left, other.left);
        if (overlap <= 0) continue;
        // Distance from the current pane center to the candidate, across the direction of movement.
        int offset = sideways
            ? std::max({0, other.top - center_y, center_y - other.bottom + 1})
            : std::max({0, other.left - center_x, center_x - other.right + 1});
        if (!best_id || gap < best_gap || (gap == best_gap && offset < best_offset)) {
            best_id = candidate_id;
            best_gap = gap;
            best_offset = offset;
        }
    }
    return best_id;
}

void Layout::set_divider(LayoutNode* node, int first_size) {
    bool horizontal = node->kind == SplitKind::kLeftRight;
    int available = (horizontal ? node->rect.width() : node->rect.height()) - divider_;
    int first_min = minimum(node->first.get(), node->kind);
    int second_min = minimum(node->second.get(), node->kind);
    if (available <= 0 || first_min + second_min > available) return;
    first_size = std::clamp(first_size, first_min, available - second_min);
    node->ratio = static_cast<double>(first_size) / available;
    arrange(area_);
}

bool Layout::move_divider_by_key(int pane_id, Direction direction, int delta) {
    bool sideways = direction == Direction::kLeft || direction == Direction::kRight;
    SplitKind wanted = sideways ? SplitKind::kLeftRight : SplitKind::kTopBottom;
    LayoutNode* node = find(root_.get(), pane_id);
    node = node ? node->parent : nullptr;
    while (node && node->kind != wanted) node = node->parent;
    if (!node) return false;
    bool forward = direction == Direction::kRight || direction == Direction::kDown;
    int size = sideways ? node->first->rect.width() : node->first->rect.height();
    set_divider(node, size + (forward ? delta : -delta));
    return true;
}

LayoutNode* Layout::divider_at(int x_pos, int y_pos, int tolerance) const {
    std::function<LayoutNode*(LayoutNode*)> visit = [&](LayoutNode* node) -> LayoutNode* {
        if (!node || node->is_leaf() || !node->rect.contains(x_pos, y_pos)) return nullptr;
        bool horizontal = node->kind == SplitKind::kLeftRight;
        int start = horizontal ? node->first->rect.right : node->first->rect.bottom;
        int position = horizontal ? x_pos : y_pos;
        if (position >= start - tolerance && position < start + divider_ + tolerance) return node;
        LayoutNode* found = visit(node->first.get());
        return found ? found : visit(node->second.get());
    };
    return visit(root_.get());
}

void Layout::drag_divider(LayoutNode* node, int x_pos, int y_pos) {
    bool horizontal = node->kind == SplitKind::kLeftRight;
    int start = horizontal ? node->rect.left : node->rect.top;
    set_divider(node, (horizontal ? x_pos : y_pos) - start - divider_ / 2);
}
