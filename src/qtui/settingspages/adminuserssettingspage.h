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

#pragma once

#include <QDialog>

#include "qtui-export.h"
#include "settingspage.h"
#include "adminmanager.h"
#include "ui_adminuserssettingspage.h"
#include "ui_adminusereditdlg.h"

class AdminUserEditDlg : public QDialog
{
    Q_OBJECT

public:
    explicit AdminUserEditDlg(QWidget* parent = nullptr);
    explicit AdminUserEditDlg(const AdminUserInfo& userInfo, QWidget* parent = nullptr);

private slots:
    void updateFormValidation();
    void onAccountTypeToggled();
    void onAddChannelClicked();
    void onRemoveChannelClicked();
    void onToggleShowPassword();
    void onSaveClicked();

private:
    void initDialog();

    Ui::AdminUserEditDlg ui;
    bool _isCreate{true};
    AdminUserInfo _userInfo;
};

class QTUI_EXPORT AdminUsersSettingsPage : public SettingsPage
{
    Q_OBJECT

public:
    explicit AdminUsersSettingsPage(QWidget* parent = nullptr);

    bool needsCoreConnection() const override { return true; }
    bool isSelectable() const override;

public slots:
    void save() override {}
    void load() override;
    void defaults() override {}

private slots:
    void populateTable();
    void onSelectionChanged();
    void onCreateUserClicked();
    void onEditUserClicked();
    void onToggleAdminClicked();
    void onRevokeTokensClicked();
    void onStopSessionClicked();
    void onDeleteUserClicked();
    void onAdminActionFailed(const QString& errorMessage);

private:
    Ui::AdminUsersSettingsPage ui;
    AdminUserInfo selectedUser() const;
    int adminCount() const;
};
