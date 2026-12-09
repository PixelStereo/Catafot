// The frame every page of the manager shares: a column of 230 px on the left (what there is, and what to do with it) and the page of the
// selected thing on the right. One place for its widths and margins, so no page drifts from the others.
#pragma once
#include <QHBoxLayout>
#include <QVBoxLayout>
#include <QWidget>

namespace devman {

// Puts `main` to the right of a new left column in `page`; returns the layout of that column
inline QVBoxLayout *sideFrame(QWidget *page, QWidget *main)
{
    auto *h = new QHBoxLayout(page);
    auto *left = new QWidget;
    left->setFixedWidth(230);
    auto *column = new QVBoxLayout(left);
    column->setContentsMargins(0, 0, 0, 0);
    h->addWidget(left);
    h->addWidget(main, 1);
    return column;
}

} // namespace devman
