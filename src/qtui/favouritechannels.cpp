/***************************************************************************
 *   Copyright (C) 2005-2026 by the Quassel Project                        *
 *   devel@quassel-irc.org                                                 *
 *                                                                         *
 *   This program is free software; you can redistribute it and/or modify  *
 *   it under the terms of the GNU General Public License as published by  *
 *   the Free Software Foundation; either version 2 of the License, or     *
 *   (at your option) version 3.                                           *
 *                                                                         *
 *   This program is distributed in the hope that it will be useful,       *
 *   but WITHOUT ANY WARRANTY; without even the implied warranty of        *
 *   MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the         *
 *   GNU General Public License for more details.                          *
 *                                                                         *
 *   You should have received a copy of the GNU General Public License     *
 *   along with this program; if not, write to the                         *
 *   Free Software Foundation, Inc.,                                       *
 *   51 Franklin Street, Fifth Floor, Boston, MA  02110-1301, USA.         *
 ***************************************************************************/

#include "favouritechannels.h"

#include <algorithm>

#include <QLabel>
#include <QListWidget>
#include <QMenu>
#include <QSet>
#include <QSignalBlocker>
#include <QVBoxLayout>

#include "bufferview.h"
#include "coreaccount.h"
#include "networkmodel.h"
#include "qtuisettings.h"

FavouriteChannels::FavouriteChannels(NetworkModel* model, QWidget* parent)
    : QWidget(parent)
    , _model(model)
    , _list(new QListWidget(this))
    , _window(parent)
{
    setObjectName("FavouriteChannels");
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(4, 4, 4, 4);
    layout->setSpacing(4);
    layout->addWidget(new QLabel(tr("Favourite Channels"), this));
    layout->addWidget(_list);
    _list->setMaximumHeight(220);
    _list->setContextMenuPolicy(Qt::CustomContextMenu);
    const auto selectChannel = [this](const QListWidgetItem* item) { emit channelSelected(BufferId(item->data(Qt::UserRole).toInt())); };
    connect(_list, &QListWidget::itemClicked, this, selectChannel);
    connect(_list, &QListWidget::itemActivated, this, selectChannel);
    connect(_list, &QWidget::customContextMenuRequested, this, [this](const QPoint& point) {
        const int row = _list->indexAt(point).row();
        if (row < 0)
            return;

        QMenu menu(this);
        addOrderActions(menu, row);
        menu.exec(_list->viewport()->mapToGlobal(point));
    });
    connect(_model, &QAbstractItemModel::rowsInserted, this, &FavouriteChannels::refresh);
    connect(_model, &QAbstractItemModel::rowsRemoved, this, &FavouriteChannels::refresh);
    connect(_model, &QAbstractItemModel::modelReset, this, &FavouriteChannels::refresh);
    connect(_model, &QAbstractItemModel::dataChanged, this, &FavouriteChannels::refresh);
    hide();
}

void FavouriteChannels::setAccount(const CoreAccount& account)
{
    // Account UUIDs identify remote accounts across connections. Keep the
    // internal Core's list stable even before its account record is saved.
    _settingsKey.clear();
    if (account.isValid()) {
        if (account.isInternal())
            _settingsKey = QStringLiteral("Internal");
        else if (!account.uuid().isNull())
            _settingsKey = account.uuid().toString(QUuid::WithoutBraces);
    }
    _order.clear();
    if (!_settingsKey.isEmpty()) {
        const auto stored = QtUiSettings("FavouriteChannels").value(_settingsKey).toList();
        QSet<BufferId> seen;
        for (const auto& value : stored) {
            const BufferId id(value.toInt());
            if (id.isValid() && !seen.contains(id)) {
                seen.insert(id);
                _order.append(id);
            }
        }
    }
    refresh();
}

void FavouriteChannels::attachToChatList(const QList<BufferViewDock*>& docks)
{
    const auto active = std::find_if(docks.cbegin(), docks.cend(), [](const auto* dock) { return dock->isActive() && dock->isChatListVisible(); });
    const auto firstVisible = std::find_if(docks.cbegin(), docks.cend(), [](const auto* dock) { return dock->isChatListVisible(); });
    const auto target = active == docks.cend() ? firstVisible : active;
    if (target == docks.cend()) {
        hide();
        if (parentWidget() != _window)
            setParent(_window);
        return;
    }

    if (parentWidget() != (*target)->QDockWidget::widget())
        (*target)->addHeaderWidget(this);
    setVisible(_list->count() > 0);
}

void FavouriteChannels::addChannelAction(QMenu* menu, BufferId buffer)
{
    if (_settingsKey.isEmpty() || _model->bufferType(buffer) != BufferInfo::ChannelBuffer)
        return;

    const bool favourite = _order.contains(buffer);
    menu->addAction(favourite ? tr("Remove from Favourites") : tr("Add to Favourites"), this, [this, buffer, favourite] {
        setFavourite(buffer, !favourite);
    });
}

void FavouriteChannels::setFavourite(BufferId buffer, bool favourite)
{
    if (_settingsKey.isEmpty() || _model->bufferType(buffer) != BufferInfo::ChannelBuffer)
        return;

    const bool alreadyFavourite = _order.contains(buffer);
    if (alreadyFavourite == favourite)
        return;

    if (favourite)
        _order.append(buffer);
    else
        _order.removeAll(buffer);

    save();
    refresh();
}

void FavouriteChannels::moveFavourite(BufferId buffer, int offset)
{
    if (offset != -1 && offset != 1)
        return;

    for (int row = 0; row < _list->count(); ++row) {
        if (_list->item(row)->data(Qt::UserRole).toInt() != buffer.toInt())
            continue;

        const int destination = row + offset;
        if (destination < 0 || destination >= _list->count())
            return;

        // Reorder only the visible entries. Keep positions of channels that
        // have not been loaded from the Core yet.
        const BufferId other(_list->item(destination)->data(Qt::UserRole).toInt());
        _order.swapItemsAt(_order.indexOf(buffer), _order.indexOf(other));
        save();
        refresh();
        return;
    }
}

void FavouriteChannels::addOrderActions(QMenu& menu, int row)
{
    const BufferId buffer(_list->item(row)->data(Qt::UserRole).toInt());
    menu.addAction(tr("Move Up"), this, [this, buffer] { moveFavourite(buffer, -1); })->setEnabled(row > 0);
    menu.addAction(tr("Move Down"), this, [this, buffer] { moveFavourite(buffer, 1); })->setEnabled(row + 1 < _list->count());
    menu.addSeparator();
    addChannelAction(&menu, buffer);
}

void FavouriteChannels::refresh()
{
    const QSignalBlocker blocker(_list);
    auto* selected = _list->currentItem();
    const QVariant selectedId = selected ? selected->data(Qt::UserRole) : QVariant();
    int row = 0;
    for (auto buffer : _order) {
        if (_model->bufferType(buffer) != BufferInfo::ChannelBuffer)
            continue;

        auto* item = _list->item(row);
        if (!item) {
            item = new QListWidgetItem(_list);
        }
        const QString label = tr("%1 (%2)").arg(_model->bufferName(buffer), _model->networkName(buffer));
        if (item->text() != label)
            item->setText(label);
        item->setData(Qt::UserRole, buffer.toInt());
        ++row;
    }
    while (_list->count() > row)
        delete _list->takeItem(row);

    const bool selectionChanged = selectedId.isValid() && (!_list->currentItem() || _list->currentItem()->data(Qt::UserRole) != selectedId);
    if (selectionChanged) {
        _list->setCurrentRow(-1);
        for (int position = 0; position < _list->count(); ++position) {
            if (_list->item(position)->data(Qt::UserRole) == selectedId) {
                _list->setCurrentRow(position);
                break;
            }
        }
    }
    setVisible(row > 0 && (!_window || parentWidget() != _window));
}

void FavouriteChannels::save()
{
    QVariantList values;
    for (auto id : _order)
        values.append(id.toInt());
    QtUiSettings("FavouriteChannels").setValue(_settingsKey, values);
}
