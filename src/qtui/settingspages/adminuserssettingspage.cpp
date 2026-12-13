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

#include "adminuserssettingspage.h"

#include <QHeaderView>
#include <QMessageBox>
#include <QTableWidgetItem>

#include "client.h"

// -----------------------------------------------------------------------------
// AdminUserEditDlg
// -----------------------------------------------------------------------------

AdminUserEditDlg::AdminUserEditDlg(QWidget* parent)
    : QDialog(parent)
    , _isCreate(true)
{
    initDialog();
    setWindowTitle(tr("Create User or Agent"));
    ui.saveButton->setText(tr("Create user or agent"));
    ui.saveButton->setEnabled(false);
}

AdminUserEditDlg::AdminUserEditDlg(const AdminUserInfo& userInfo, QWidget* parent)
    : QDialog(parent)
    , _isCreate(false)
    , _userInfo(userInfo)
{
    initDialog();
    setWindowTitle(tr("Edit User or Agent"));
    ui.saveButton->setText(tr("Save"));

    ui.usernameEdit->setText(_userInfo.username);
    ui.usernameEdit->setReadOnly(true);

    ui.passwordLabel->hide();
    ui.passwordEdit->hide();
    ui.showPasswordButton->hide();

    if (_userInfo.accountType == AccountType::Agent) {
        ui.agentRadio->setChecked(true);
    }
    else {
        ui.humanRadio->setChecked(true);
    }

    ui.adminCheckBox->setChecked(_userInfo.isAdmin);

    ui.restrictChannelsBox->setChecked(_userInfo.agentPolicy.restrictToAllowedChannels);
    ui.channelList->addItems(_userInfo.agentPolicy.allowedChannels);
    ui.allowPrivateMessagesBox->setChecked(_userInfo.agentPolicy.allowPrivateMessages);
    ui.allowNetworkModBox->setChecked(_userInfo.agentPolicy.allowNetworkModification);
    ui.allowChannelAdminBox->setChecked(_userInfo.agentPolicy.allowChannelAdmin);
    ui.readOnlyBox->setChecked(_userInfo.agentPolicy.readOnly);
    ui.maxMessagesSpinBox->setValue(_userInfo.agentPolicy.maxMessagesPerMinute);

    onAccountTypeToggled();
    ui.saveButton->setEnabled(true);
}

void AdminUserEditDlg::initDialog()
{
    ui.setupUi(this);
    setModal(true);

    /* CPD-OFF -- boilerplate Qt signal-slot bindings */
    connect(ui.humanRadio, &QRadioButton::toggled, this, &AdminUserEditDlg::onAccountTypeToggled);
    connect(ui.agentRadio, &QRadioButton::toggled, this, &AdminUserEditDlg::onAccountTypeToggled);

    connect(ui.usernameEdit, &QLineEdit::textChanged, this, &AdminUserEditDlg::updateFormValidation);
    connect(ui.passwordEdit, &QLineEdit::textChanged, this, &AdminUserEditDlg::updateFormValidation);

    connect(ui.channelEdit, &QLineEdit::returnPressed, this, &AdminUserEditDlg::onAddChannelClicked);
    connect(ui.addChannelButton, &QPushButton::clicked, this, &AdminUserEditDlg::onAddChannelClicked);
    connect(ui.removeChannelButton, &QPushButton::clicked, this, &AdminUserEditDlg::onRemoveChannelClicked);

    connect(ui.channelList, &QListWidget::itemSelectionChanged, this, [this]() {
        ui.removeChannelButton->setEnabled(!ui.channelList->selectedItems().isEmpty());
    });

    connect(ui.showPasswordButton, &QPushButton::clicked, this, &AdminUserEditDlg::onToggleShowPassword);
    connect(ui.cancelButton, &QPushButton::clicked, this, &QDialog::reject);
    connect(ui.saveButton, &QPushButton::clicked, this, &AdminUserEditDlg::onSaveClicked);
    /* CPD-ON */

    onAccountTypeToggled();
}

void AdminUserEditDlg::updateFormValidation()
{
    if (!_isCreate)
        return;

    bool hasUsername = !ui.usernameEdit->text().trimmed().isEmpty();
    bool hasPassword = !ui.passwordEdit->text().isEmpty();
    ui.saveButton->setEnabled(hasUsername && hasPassword);
}

void AdminUserEditDlg::onAccountTypeToggled()
{
    bool isAgent = ui.agentRadio->isChecked();
    if (isAgent) {
        ui.adminCheckBox->setChecked(false);
        ui.adminCheckBox->setEnabled(false);
        ui.agentPolicyGroup->setEnabled(true);
    }
    else {
        ui.adminCheckBox->setEnabled(true);
        ui.agentPolicyGroup->setEnabled(false);
    }
}

void AdminUserEditDlg::onAddChannelClicked()
{
    QString channel = ui.channelEdit->text().trimmed();
    if (!channel.isEmpty()) {
        if (ui.channelList->findItems(channel, Qt::MatchExactly).isEmpty()) {
            ui.channelList->addItem(channel);
        }
        ui.channelEdit->clear();
    }
}

void AdminUserEditDlg::onRemoveChannelClicked()
{
    const auto selected = ui.channelList->selectedItems();
    for (auto* item : selected) {
        delete item;
    }
}

void AdminUserEditDlg::onToggleShowPassword()
{
    if (ui.passwordEdit->echoMode() == QLineEdit::Password) {
        ui.passwordEdit->setEchoMode(QLineEdit::Normal);
        ui.showPasswordButton->setText(tr("Hide"));
    }
    else {
        ui.passwordEdit->setEchoMode(QLineEdit::Password);
        ui.showPasswordButton->setText(tr("Show"));
    }
}

void AdminUserEditDlg::onSaveClicked()
{
    if (!Client::adminManager())
        return;

    AccountType accountType = ui.agentRadio->isChecked() ? AccountType::Agent : AccountType::Human;
    bool isAdmin = (accountType == AccountType::Human) && ui.adminCheckBox->isChecked();

    AgentPolicy policy;
    policy.restrictToAllowedChannels = ui.restrictChannelsBox->isChecked();
    for (int i = 0; i < ui.channelList->count(); ++i) {
        policy.allowedChannels << ui.channelList->item(i)->text();
    }
    policy.allowPrivateMessages = ui.allowPrivateMessagesBox->isChecked();
    policy.allowNetworkModification = ui.allowNetworkModBox->isChecked();
    policy.allowChannelAdmin = ui.allowChannelAdminBox->isChecked();
    policy.readOnly = ui.readOnlyBox->isChecked();
    policy.maxMessagesPerMinute = ui.maxMessagesSpinBox->value();

    if (_isCreate) {
        QString username = ui.usernameEdit->text().trimmed();
        QString password = ui.passwordEdit->text();
        Client::adminManager()->requestCreateUser(username, password, static_cast<int>(accountType), isAdmin, policy.toVariantMap());
    }
    else {
        if (accountType != _userInfo.accountType) {
            Client::adminManager()->requestSetAccountType(_userInfo.userId, static_cast<int>(accountType));
        }
        if (isAdmin != _userInfo.isAdmin) {
            Client::adminManager()->requestSetUserAdmin(_userInfo.userId, isAdmin);
        }
        if (accountType == AccountType::Agent || !(policy == _userInfo.agentPolicy)) {
            Client::adminManager()->requestSetAgentPolicy(_userInfo.userId, policy.toVariantMap());
        }
    }

    accept();
}

// -----------------------------------------------------------------------------
// AdminUsersSettingsPage
// -----------------------------------------------------------------------------

AdminUsersSettingsPage::AdminUsersSettingsPage(QWidget* parent)
    : SettingsPage(tr("Administration"), tr("Users & Agents"), parent)
{
    ui.setupUi(this);

    ui.usersTable->horizontalHeader()->setSectionResizeMode(QHeaderView::ResizeToContents);
    ui.usersTable->horizontalHeader()->setSectionResizeMode(1, QHeaderView::Stretch); // username column stretches

    /* CPD-OFF -- boilerplate Qt signal-slot bindings */
    connect(ui.createUserButton, &QPushButton::clicked, this, &AdminUsersSettingsPage::onCreateUserClicked);
    connect(ui.refreshButton, &QPushButton::clicked, this, [this]() {
        if (Client::adminManager()) {
            Client::adminManager()->requestRefreshUsers();
        }
    });

    connect(ui.editUserButton, &QPushButton::clicked, this, &AdminUsersSettingsPage::onEditUserClicked);
    connect(ui.toggleAdminButton, &QPushButton::clicked, this, &AdminUsersSettingsPage::onToggleAdminClicked);
    connect(ui.revokeTokensButton, &QPushButton::clicked, this, &AdminUsersSettingsPage::onRevokeTokensClicked);
    connect(ui.stopSessionButton, &QPushButton::clicked, this, &AdminUsersSettingsPage::onStopSessionClicked);
    connect(ui.deleteUserButton, &QPushButton::clicked, this, &AdminUsersSettingsPage::onDeleteUserClicked);

    connect(ui.usersTable, &QTableWidget::itemSelectionChanged, this, &AdminUsersSettingsPage::onSelectionChanged);
    connect(ui.usersTable, &QTableWidget::itemDoubleClicked, this, &AdminUsersSettingsPage::onEditUserClicked);
    /* CPD-ON */
}

bool AdminUsersSettingsPage::isSelectable() const
{
    return Client::isConnected()
        && Client::isCoreFeatureEnabled(Quassel::Feature::McpTokenManagement)
        && Client::adminManager()
        && Client::adminManager()->isAdmin();
}

void AdminUsersSettingsPage::load()
{
    if (Client::adminManager()) {
        disconnect(Client::adminManager(), nullptr, this, nullptr);
        connect(Client::adminManager(), &AdminManager::usersUpdated, this, &AdminUsersSettingsPage::populateTable);
        connect(Client::adminManager(), &AdminManager::adminActionFailed, this, &AdminUsersSettingsPage::onAdminActionFailed);
        Client::adminManager()->requestRefreshUsers();
    }

    populateTable();
}

int AdminUsersSettingsPage::adminCount() const
{
    if (!Client::adminManager())
        return 0;

    int count = 0;
    for (const auto& user : Client::adminManager()->users()) {
        if (user.isAdmin)
            count++;
    }
    return count;
}

AdminUserInfo AdminUsersSettingsPage::selectedUser() const
{
    int row = ui.usersTable->currentRow();
    if (row < 0 || !Client::adminManager())
        return AdminUserInfo();

    QTableWidgetItem* item = ui.usersTable->item(row, 0);
    if (!item)
        return AdminUserInfo();

    UserId uid(item->data(Qt::UserRole).toInt());
    for (const auto& user : Client::adminManager()->users()) {
        if (user.userId == uid)
            return user;
    }

    return AdminUserInfo();
}

void AdminUsersSettingsPage::populateTable()
{
    const QList<AdminUserInfo> users = Client::adminManager() ? Client::adminManager()->users() : QList<AdminUserInfo>();

    ui.usersTable->setRowCount(0);
    ui.usersTable->setSortingEnabled(false);

    for (int row = 0; row < users.size(); ++row) {
        const auto& user = users.at(row);
        ui.usersTable->insertRow(row);

        QString authStr = user.authenticator.isEmpty() ? tr("Database") : user.authenticator;
        QString typeStr = (user.accountType == AccountType::Agent) ? tr("Agent") : tr("Human");
        QString adminStr = user.isAdmin ? tr("Admin") : tr("User");
        QString sessionStr = user.sessionActive ? tr("Active") : tr("Stopped");

        QString channelLockStr;
        if (user.accountType == AccountType::Human || !user.agentPolicy.restrictToAllowedChannels) {
            channelLockStr = tr("Unrestricted");
        }
        else if (user.agentPolicy.allowedChannels.isEmpty()) {
            channelLockStr = tr("Locked (0 channels)");
        }
        else {
            channelLockStr = tr("%n allowed channel(s)", "", user.agentPolicy.allowedChannels.size());
        }

        QString tokensStr = tr("%n active", "", user.activeMcpTokenCount);

        auto* idItem = new QTableWidgetItem(QString::number(user.userId.toInt()));
        idItem->setData(Qt::UserRole, user.userId.toInt());

        /* CPD-OFF -- boilerplate Qt table item configuration */
        auto* usernameItem = new QTableWidgetItem(user.username);
        auto* authItem = new QTableWidgetItem(authStr);
        auto* typeItem = new QTableWidgetItem(typeStr);
        auto* adminItem = new QTableWidgetItem(adminStr);
        auto* sessionItem = new QTableWidgetItem(sessionStr);
        auto* channelLockItem = new QTableWidgetItem(channelLockStr);
        auto* tokensItem = new QTableWidgetItem(tokensStr);

        idItem->setFlags(idItem->flags() & ~Qt::ItemIsEditable);
        usernameItem->setFlags(usernameItem->flags() & ~Qt::ItemIsEditable);
        authItem->setFlags(authItem->flags() & ~Qt::ItemIsEditable);
        typeItem->setFlags(typeItem->flags() & ~Qt::ItemIsEditable);
        adminItem->setFlags(adminItem->flags() & ~Qt::ItemIsEditable);
        sessionItem->setFlags(sessionItem->flags() & ~Qt::ItemIsEditable);
        channelLockItem->setFlags(channelLockItem->flags() & ~Qt::ItemIsEditable);
        tokensItem->setFlags(tokensItem->flags() & ~Qt::ItemIsEditable);
        /* CPD-ON */

        ui.usersTable->setItem(row, 0, idItem);
        ui.usersTable->setItem(row, 1, usernameItem);
        ui.usersTable->setItem(row, 2, authItem);
        ui.usersTable->setItem(row, 3, typeItem);
        ui.usersTable->setItem(row, 4, adminItem);
        ui.usersTable->setItem(row, 5, sessionItem);
        ui.usersTable->setItem(row, 6, channelLockItem);
        ui.usersTable->setItem(row, 7, tokensItem);
    }

    ui.usersTable->setSortingEnabled(true);
    onSelectionChanged();
}

void AdminUsersSettingsPage::onSelectionChanged()
{
    AdminUserInfo user = selectedUser();
    if (!user.userId.isValid()) {
        ui.editUserButton->setEnabled(false);
        ui.toggleAdminButton->setEnabled(false);
        ui.toggleAdminButton->setText(tr("Demote/Promote Admin"));
        ui.revokeTokensButton->setEnabled(false);
        ui.stopSessionButton->setEnabled(false);
        ui.deleteUserButton->setEnabled(false);
        return;
    }

    ui.editUserButton->setEnabled(true);

    bool isSelf = (user.username == Client::currentCoreAccount().user());
    bool isLastAdmin = user.isAdmin && (adminCount() <= 1);

    if (user.isAdmin) {
        ui.toggleAdminButton->setText(tr("Demote Admin"));
        ui.toggleAdminButton->setEnabled(!isLastAdmin && (user.accountType != AccountType::Agent));
    }
    else {
        ui.toggleAdminButton->setText(tr("Promote Admin"));
        ui.toggleAdminButton->setEnabled(user.accountType != AccountType::Agent);
    }

    ui.revokeTokensButton->setEnabled(user.activeMcpTokenCount > 0);
    ui.stopSessionButton->setEnabled(user.sessionActive);
    ui.deleteUserButton->setEnabled(!isSelf && !isLastAdmin);
}

void AdminUsersSettingsPage::onCreateUserClicked()
{
    AdminUserEditDlg dlg(this);
    dlg.exec();
}

void AdminUsersSettingsPage::onEditUserClicked()
{
    AdminUserInfo user = selectedUser();
    if (!user.userId.isValid())
        return;

    AdminUserEditDlg dlg(user, this);
    dlg.exec();
}

void AdminUsersSettingsPage::onToggleAdminClicked()
{
    AdminUserInfo user = selectedUser();
    if (!user.userId.isValid() || !Client::adminManager())
        return;

    QString action = user.isAdmin ? tr("demote '%1' from administrator").arg(user.username)
                                  : tr("promote '%1' to administrator").arg(user.username);

    if (QMessageBox::question(this, tr("Change Admin Status"),
                              tr("Are you sure you want to %1?").arg(action),
                              QMessageBox::Yes | QMessageBox::No, QMessageBox::No) == QMessageBox::Yes) {
        Client::adminManager()->requestSetUserAdmin(user.userId, !user.isAdmin);
    }
}

/* CPD-OFF -- user confirmation action dispatchers */
void AdminUsersSettingsPage::onRevokeTokensClicked()
{
    AdminUserInfo user = selectedUser();
    if (!user.userId.isValid() || !Client::adminManager())
        return;

    if (QMessageBox::question(this, tr("Revoke Tokens"),
                              tr("Are you sure you want to revoke all active tokens for user '%1'?").arg(user.username),
                              QMessageBox::Yes | QMessageBox::No, QMessageBox::No) == QMessageBox::Yes) {
        Client::adminManager()->requestRevokeAllUserTokens(user.userId);
    }
}

void AdminUsersSettingsPage::onStopSessionClicked()
{
    AdminUserInfo user = selectedUser();
    if (!user.userId.isValid() || !Client::adminManager())
        return;

    if (QMessageBox::question(this, tr("Stop Session"),
                              tr("Are you sure you want to stop the active session for user '%1'?").arg(user.username),
                              QMessageBox::Yes | QMessageBox::No, QMessageBox::No) == QMessageBox::Yes) {
        Client::adminManager()->requestStopUserSession(user.userId);
    }
}

void AdminUsersSettingsPage::onDeleteUserClicked()
{
    AdminUserInfo user = selectedUser();
    if (!user.userId.isValid() || !Client::adminManager())
        return;

    if (QMessageBox::question(this, tr("Delete User"),
                              tr("Are you sure you want to delete user '%1'? This action cannot be undone.").arg(user.username),
                              QMessageBox::Yes | QMessageBox::No, QMessageBox::No) == QMessageBox::Yes) {
        Client::adminManager()->requestDeleteUser(user.userId);
    }
}
/* CPD-ON */

void AdminUsersSettingsPage::onAdminActionFailed(const QString& errorMessage)
{
    QMessageBox::warning(this, tr("Admin Action Failed"), errorMessage);
}
