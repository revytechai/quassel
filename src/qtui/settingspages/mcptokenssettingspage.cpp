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

#include "mcptokenssettingspage.h"

#include <QApplication>
#include <QClipboard>
#include <QHeaderView>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMessageBox>
#include <QPushButton>
#include <QTableWidgetItem>
#include <QTimer>

#include "client.h"
#include "quassel.h"

namespace {
QString clientMcpEndpoint()
{
    const auto relayEndpoint = Client::mcpPassthroughEndpoint();
    if (!relayEndpoint.isEmpty())
        return relayEndpoint;

    auto* manager = Client::mcpTokenManager();
    return manager ? manager->endpointForClient(relayEndpoint, Client::currentCoreAccount().hostName(), Client::internalCore())
                   : QString{};
}
}

// -----------------------------------------------------------------------------
// McpTokenCreateDlg
// -----------------------------------------------------------------------------

McpTokenCreateDlg::McpTokenCreateDlg(QWidget* parent)
    : QDialog(parent)
{
    ui.setupUi(this);
    setModal(true);

    ui.expiryCombo->addItem(tr("In 7 days"), 7);
    ui.expiryCombo->addItem(tr("In 30 days"), 30);
    ui.expiryCombo->addItem(tr("In 90 days"), 90);
    ui.expiryCombo->addItem(tr("In 1 year"), 365);
    ui.expiryCombo->addItem(tr("Does not expire"), 0);
    ui.expiryCombo->setCurrentIndex(1); // Default: 30 days

    bool isAdmin = Client::mcpTokenManager() && Client::mcpTokenManager()->userIsAdmin();
    ui.adminCheckBox->setVisible(isAdmin);
    ui.adminCheckBox->setEnabled(isAdmin);

    ui.tokenEdit->setEchoMode(QLineEdit::Password);

    /* CPD-OFF -- boilerplate Qt signal-slot bindings */
    connect(ui.nameEdit, &QLineEdit::textChanged, this, &McpTokenCreateDlg::updateFormValidation);
    connect(ui.readCheckBox, &QCheckBox::toggled, this, &McpTokenCreateDlg::updateFormValidation);
    connect(ui.writeCheckBox, &QCheckBox::toggled, this, &McpTokenCreateDlg::updateFormValidation);
    connect(ui.adminCheckBox, &QCheckBox::toggled, this, &McpTokenCreateDlg::updateFormValidation);

    connect(ui.cancelButton, &QPushButton::clicked, this, &QDialog::reject);
    connect(ui.doneButton, &QPushButton::clicked, this, &QDialog::accept);
    connect(ui.createButton, &QPushButton::clicked, this, &McpTokenCreateDlg::onCreateClicked);

    connect(ui.showTokenButton, &QPushButton::clicked, this, &McpTokenCreateDlg::onToggleShowToken);
    connect(ui.copyTokenButton, &QPushButton::clicked, this, &McpTokenCreateDlg::onCopyTokenClicked);
    connect(ui.copyJsonButton, &QPushButton::clicked, this, &McpTokenCreateDlg::onCopyJsonClicked);

    if (Client::mcpTokenManager()) {
        connect(Client::mcpTokenManager(), &McpTokenManager::tokenCreated, this, &McpTokenCreateDlg::onTokenCreated);
        connect(Client::mcpTokenManager(), &McpTokenManager::tokenCreateFailed, this, &McpTokenCreateDlg::onTokenCreateFailed);
    }
    /* CPD-ON */

    if (auto* client = Client::instanceOrNull())
        connect(client, &Client::disconnected, this, &QDialog::reject);

    updateFormValidation();
}

void McpTokenCreateDlg::updateFormValidation()
{
    bool hasName = !ui.nameEdit->text().trimmed().isEmpty();
    bool hasScope = ui.readCheckBox->isChecked() || ui.writeCheckBox->isChecked()
                    || (ui.adminCheckBox->isVisible() && ui.adminCheckBox->isChecked());
    ui.createButton->setEnabled(hasName && hasScope && !_createPending);
}

void McpTokenCreateDlg::onCreateClicked()
{
    if (_createPending)
        return;
    if (!Client::mcpTokenManager()) {
        QMessageBox::warning(this, tr("Error"), tr("Client is not connected to an MCP-capable core."));
        return;
    }

    _createPending = true;
    updateFormValidation();

    uint32_t scopes = 0;
    if (ui.readCheckBox->isChecked())
        scopes |= static_cast<uint32_t>(McpTokenScope::Read);
    if (ui.writeCheckBox->isChecked())
        scopes |= static_cast<uint32_t>(McpTokenScope::Write);
    if (ui.adminCheckBox->isVisible() && ui.adminCheckBox->isChecked())
        scopes |= static_cast<uint32_t>(McpTokenScope::Admin);

    int expiryDays = ui.expiryCombo->currentData().toInt();
    QString name = ui.nameEdit->text().trimmed();

    Client::mcpTokenManager()->requestCreateTokenWithReply(name, scopes, expiryDays);
}

void McpTokenCreateDlg::onTokenCreated(const QString& /*id*/, const QString& /*name*/, const QString& rawToken, const QString& /*prefix*/, uint32_t /*scopes*/, const QDateTime& /*expiresAt*/)
{
    if (!_createPending)
        return;
    _createPending = false;
    _rawToken = rawToken;
    ui.tokenEdit->setText(rawToken);

    const auto endpoint = clientMcpEndpoint();
    ui.copyJsonButton->setEnabled(!endpoint.isEmpty());
    if (endpoint.isEmpty()) {
        ui.jsonEdit->setPlainText(tr("No MCP HTTP endpoint is available from this client."));
    }
    else {
        const QJsonObject server{{"url", endpoint}, {"headers", QJsonObject{{"Authorization", QStringLiteral("Bearer ") + rawToken}}}};
        const QJsonObject config{{"mcpServers", QJsonObject{{"quassel", server}}}};
        ui.jsonEdit->setPlainText(QString::fromUtf8(QJsonDocument(config).toJson()));
    }
    ui.stackedWidget->setCurrentIndex(1);
}

void McpTokenCreateDlg::onTokenCreateFailed(const QString& errorMessage)
{
    if (!_createPending)
        return;
    _createPending = false;
    updateFormValidation();
    QMessageBox::warning(this, tr("Failed to Create Token"), errorMessage);
}

void McpTokenCreateDlg::onToggleShowToken()
{
    if (ui.tokenEdit->echoMode() == QLineEdit::Password) {
        ui.tokenEdit->setEchoMode(QLineEdit::Normal);
        ui.showTokenButton->setText(tr("Hide"));
    }
    else {
        ui.tokenEdit->setEchoMode(QLineEdit::Password);
        ui.showTokenButton->setText(tr("Show"));
    }
}

void McpTokenCreateDlg::onCopyTokenClicked()
{
    QClipboard* clipboard = QApplication::clipboard();
    clipboard->setText(_rawToken);

    ui.copyTokenButton->setText(tr("Copied!"));
    QTimer::singleShot(2000, this, [this]() {
        ui.copyTokenButton->setText(tr("Copy"));
    });
}

void McpTokenCreateDlg::onCopyJsonClicked()
{
    QClipboard* clipboard = QApplication::clipboard();
    clipboard->setText(ui.jsonEdit->toPlainText());

    ui.copyJsonButton->setText(tr("Copied!"));
    QTimer::singleShot(2000, this, [this]() {
        ui.copyJsonButton->setText(tr("Copy JSON"));
    });
}

// -----------------------------------------------------------------------------
// McpTokensSettingsPage
// -----------------------------------------------------------------------------

McpTokensSettingsPage::McpTokensSettingsPage(QWidget* parent)
    : SettingsPage(Quassel::runMode() == Quassel::Monolithic ? tr("Interface") : tr("Remote Cores"), tr("MCP Tokens"), parent)
{
    ui.setupUi(this);

    ui.tokenTable->horizontalHeader()->setStretchLastSection(false);
    ui.tokenTable->horizontalHeader()->setSectionResizeMode(QHeaderView::ResizeToContents);
    ui.tokenTable->horizontalHeader()->setSectionResizeMode(1, QHeaderView::Stretch); // Name column stretches

    connect(ui.createTokenButton, &QPushButton::clicked, this, &McpTokensSettingsPage::onCreateTokenClicked);
    connect(ui.revokeTokenButton, &QPushButton::clicked, this, &McpTokensSettingsPage::onRevokeTokenClicked);
    connect(ui.tokenTable, &QTableWidget::itemSelectionChanged, this, &McpTokensSettingsPage::onSelectionChanged);
}

bool McpTokensSettingsPage::isSelectable() const
{
    return Client::isConnected() && Client::isCoreFeatureEnabled(Quassel::Feature::McpTokenManagement);
}

void McpTokensSettingsPage::load()
{
    if (Client::mcpTokenManager()) {
        disconnect(Client::mcpTokenManager(), nullptr, this, nullptr);
        connect(Client::mcpTokenManager(), &McpTokenManager::tokensUpdated, this, &McpTokensSettingsPage::onTokensUpdated);
        connect(Client::mcpTokenManager(), &McpTokenManager::tokenRevoked, this, &McpTokensSettingsPage::onTokenRevoked);
        connect(Client::mcpTokenManager(), &McpTokenManager::mcpEnabledSet, this, &McpTokensSettingsPage::updateServerStatus);
        connect(Client::mcpTokenManager(), &McpTokenManager::mcpEndpointUrlsSet, this, &McpTokensSettingsPage::updateServerStatus);
    }

    if (auto* client = Client::instanceOrNull()) {
        connect(client, &Client::mcpPassthroughEndpointChanged, this, &McpTokensSettingsPage::updateServerStatus, Qt::UniqueConnection);
    }
    updateServerStatus();
    populateTable();
}

void McpTokensSettingsPage::updateServerStatus()
{
    ui.createTokenButton->setEnabled(Client::isConnected() && Client::isCoreFeatureEnabled(Quassel::Feature::McpTokenReplies));
    if (!Client::isConnected() || !Client::mcpTokenManager()) {
        ui.statusLabel->setText(tr("Not connected to core or MCP feature unavailable"));
        return;
    }

    const auto localEndpoint = Client::mcpPassthroughEndpoint();
    if (!localEndpoint.isEmpty()) {
        ui.statusLabel->setText(tr("MCP passthrough: Running (%1)").arg(localEndpoint));
    }
    else if (const auto endpoint = clientMcpEndpoint(); !endpoint.isEmpty()) {
        ui.statusLabel->setText(tr("MCP Server: Running (%1)").arg(endpoint));
    }
    else {
        ui.statusLabel->setText(tr("MCP is unavailable. Enable a Core MCP transport or connect a Client with passthrough enabled."));
    }
}

void McpTokensSettingsPage::populateTable()
{
    const QList<McpTokenInfo> tokens = Client::mcpTokenManager() ? Client::mcpTokenManager()->tokens() : QList<McpTokenInfo>();

    ui.tokenTable->setRowCount(0);
    ui.tokenTable->setSortingEnabled(false);

    QDateTime nowUtc = QDateTime::currentDateTimeUtc();

    for (int row = 0; row < tokens.size(); ++row) {
        const auto& token = tokens.at(row);
        ui.tokenTable->insertRow(row);

        bool isExpired = token.expiresAt.isValid() && token.expiresAt < nowUtc;
        QString statusStr;
        if (token.revoked) {
            statusStr = tr("Revoked");
        }
        else if (isExpired) {
            statusStr = tr("Expired");
        }
        else {
            statusStr = tr("Active");
        }

        QStringList scopesList;
        if (token.scopes & static_cast<uint32_t>(McpTokenScope::Read))
            scopesList << tr("Read");
        if (token.scopes & static_cast<uint32_t>(McpTokenScope::Write))
            scopesList << tr("Write");
        if (token.scopes & static_cast<uint32_t>(McpTokenScope::Admin))
            scopesList << tr("Admin");
        QString scopesStr = scopesList.join(", ");

        QString createdStr = token.createdAt.isValid()
            ? QLocale().toString(token.createdAt.toLocalTime(), QLocale::ShortFormat)
            : QString();

        QString lastUsedStr = token.lastUsedAt.isValid()
            ? QLocale().toString(token.lastUsedAt.toLocalTime(), QLocale::ShortFormat)
            : tr("Not yet");

        QString expiresStr = token.expiresAt.isValid()
            ? QLocale().toString(token.expiresAt.toLocalTime(), QLocale::ShortFormat)
            : tr("Does not expire");

        auto* statusItem = new QTableWidgetItem(statusStr);
        statusItem->setData(Qt::UserRole, token.id);
        statusItem->setData(Qt::UserRole + 1, token.name);
        statusItem->setData(Qt::UserRole + 2, token.revoked);
        statusItem->setData(Qt::UserRole + 3, isExpired);

        /* CPD-OFF -- boilerplate Qt table item configuration */
        auto* nameItem = new QTableWidgetItem(token.name);
        auto* prefixItem = new QTableWidgetItem(token.prefix);
        auto* scopesItem = new QTableWidgetItem(scopesStr);
        auto* createdItem = new QTableWidgetItem(createdStr);
        auto* lastUsedItem = new QTableWidgetItem(lastUsedStr);
        auto* expiresItem = new QTableWidgetItem(expiresStr);

        statusItem->setFlags(statusItem->flags() & ~Qt::ItemIsEditable);
        nameItem->setFlags(nameItem->flags() & ~Qt::ItemIsEditable);
        prefixItem->setFlags(prefixItem->flags() & ~Qt::ItemIsEditable);
        scopesItem->setFlags(scopesItem->flags() & ~Qt::ItemIsEditable);
        createdItem->setFlags(createdItem->flags() & ~Qt::ItemIsEditable);
        lastUsedItem->setFlags(lastUsedItem->flags() & ~Qt::ItemIsEditable);
        expiresItem->setFlags(expiresItem->flags() & ~Qt::ItemIsEditable);
        /* CPD-ON */

        ui.tokenTable->setItem(row, 0, statusItem);
        ui.tokenTable->setItem(row, 1, nameItem);
        ui.tokenTable->setItem(row, 2, prefixItem);
        ui.tokenTable->setItem(row, 3, scopesItem);
        ui.tokenTable->setItem(row, 4, createdItem);
        ui.tokenTable->setItem(row, 5, lastUsedItem);
        ui.tokenTable->setItem(row, 6, expiresItem);

        auto* revokeBtn = new QPushButton(tr("Revoke"));
        revokeBtn->setEnabled(!token.revoked && !isExpired);
        QString tokenId = token.id;
        QString tokenName = token.name;
        connect(revokeBtn, &QPushButton::clicked, this, [this, tokenId, tokenName]() {
            if (QMessageBox::question(this, tr("Revoke MCP Token"),
                                      tr("Are you sure you want to revoke token '%1'? This action cannot be undone.").arg(tokenName),
                                      QMessageBox::Yes | QMessageBox::No, QMessageBox::No) == QMessageBox::Yes) {
                if (Client::mcpTokenManager()) {
                    Client::mcpTokenManager()->requestRevokeToken(tokenId);
                }
            }
        });
        ui.tokenTable->setCellWidget(row, 7, revokeBtn);
    }

    ui.tokenTable->setSortingEnabled(true);
    ui.emptyLabel->setVisible(tokens.isEmpty());
    ui.tokenTable->setVisible(!tokens.isEmpty());

    onSelectionChanged();
}

void McpTokensSettingsPage::onSelectionChanged()
{
    int row = ui.tokenTable->currentRow();
    if (row < 0) {
        ui.revokeTokenButton->setEnabled(false);
        return;
    }

    QTableWidgetItem* item = ui.tokenTable->item(row, 0);
    if (!item) {
        ui.revokeTokenButton->setEnabled(false);
        return;
    }

    bool revoked = item->data(Qt::UserRole + 2).toBool();
    bool expired = item->data(Qt::UserRole + 3).toBool();
    ui.revokeTokenButton->setEnabled(!revoked && !expired);
}

void McpTokensSettingsPage::onCreateTokenClicked()
{
    McpTokenCreateDlg dlg(this);
    dlg.exec();
}

void McpTokensSettingsPage::onRevokeTokenClicked()
{
    int row = ui.tokenTable->currentRow();
    if (row < 0)
        return;

    QTableWidgetItem* item = ui.tokenTable->item(row, 0);
    if (!item)
        return;

    QString tokenId = item->data(Qt::UserRole).toString();
    QString tokenName = item->data(Qt::UserRole + 1).toString();

    if (QMessageBox::question(this, tr("Revoke MCP Token"),
                              tr("Are you sure you want to revoke token '%1'? This action cannot be undone.").arg(tokenName),
                              QMessageBox::Yes | QMessageBox::No, QMessageBox::No) == QMessageBox::Yes) {
        if (Client::mcpTokenManager()) {
            Client::mcpTokenManager()->requestRevokeToken(tokenId);
        }
    }
}

void McpTokensSettingsPage::onTokensUpdated()
{
    populateTable();
}

void McpTokensSettingsPage::onTokenRevoked(const QString& /*tokenId*/)
{
    populateTable();
}
