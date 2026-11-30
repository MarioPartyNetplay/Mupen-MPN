/*
 * Rosalie's Mupen GUI - https://github.com/Rosalie241/RMG
 *  Copyright (C) 2020-2026 Rosalie Wanders <rosalie@mailbox.org>
 *
 *  This program is free software: you can redistribute it and/or modify
 *  it under the terms of the GNU General Public License version 3.
 *  You should have received a copy of the GNU General Public License
 *  along with this program. If not, see <https://www.gnu.org/licenses/>.
 */
#include "BoardDownloaderDialog.hpp"
#include "BoardDownloaderDetailDialog.hpp"
#include "BoardDownloaderCommon.hpp"
#include "BoardProjectCardWidget.hpp"
#include "Utilities/QtMessageBox.hpp"

#include <RMG-Core/Settings.hpp>

#include <QAbstractItemView>
#include <QDir>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFont>
#include <QIcon>
#include <QInputDialog>
#include <QJsonArray>
#include <QJsonDocument>
#include <QListWidgetItem>
#include <QMessageBox>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QPalette>
#include <QPushButton>
#include <QSignalBlocker>
#include <QSize>
#include <QSizePolicy>
#include <QUrlQuery>

#include <algorithm>

using namespace UserInterface::Dialog;
using namespace Utilities;

namespace
{

constexpr int kProjectIdRole = Qt::UserRole;
constexpr int kMaxParallelEnrichment = 6;
constexpr int kSearchDebounceMs = 80;

int jsonInt(const QJsonObject& object, const QStringList& keys)
{
    for (const QString& key : keys)
    {
        if (!object.contains(key))
        {
            continue;
        }

        const int value = object.value(key).toInt();
        if (value > 0)
        {
            return value;
        }
    }

    return 0;
}

QString jsonString(const QJsonObject& object, const QStringList& keys)
{
    for (const QString& key : keys)
    {
        const QString value = object.value(key).toString().trimmed();
        if (!value.isEmpty())
        {
            return value;
        }
    }

    return {};
}

bool jsonFlag(const QJsonObject& object, const QStringList& keys)
{
    for (const QString& key : keys)
    {
        if (!object.contains(key))
        {
            continue;
        }
        const QJsonValue value = object.value(key);
        if (value.isBool())
        {
            return value.toBool();
        }
        if (value.toInt() != 0)
        {
            return true;
        }
    }
    return false;
}

QJsonObject normalizeProjectDetails(const QJsonObject& details,
                                    const QString& projectName,
                                    int gameId,
                                    const QString& author)
{
    QJsonObject normalized = details;
    normalized.insert(QStringLiteral("name"), normalized.value(QStringLiteral("name")).toString(projectName));
    normalized.insert(QStringLiteral("author"), normalized.value(QStringLiteral("author")).toString(author));
    normalized.insert(QStringLiteral("creation_date"), normalized.value(QStringLiteral("creation_date")).toString());

    const int resolvedGameId = gameId > 0 ? gameId : gameIdFromJson(normalized);
    if (resolvedGameId > 0)
    {
        normalized.insert(QStringLiteral("gameId"), resolvedGameId);
    }

    normalized.insert(QStringLiteral("custom_events"),
                      normalized.contains(QStringLiteral("customEvents"))
                          ? normalized.value(QStringLiteral("customEvents")).toBool()
                          : normalized.value(QStringLiteral("custom_events")).toInt() != 0);
    normalized.insert(QStringLiteral("custom_music"),
                      normalized.contains(QStringLiteral("customMusic"))
                          ? normalized.value(QStringLiteral("customMusic")).toBool()
                          : normalized.value(QStringLiteral("custom_music")).toInt() != 0);
    return normalized;
}

QJsonArray projectListResultsFromDocument(const QJsonDocument& document, QString& errorMessage)
{
    errorMessage.clear();

    if (document.isArray())
    {
        return document.array();
    }

    if (document.isObject())
    {
        const QJsonObject object = document.object();
        if (object.contains(QStringLiteral("error")))
        {
            errorMessage = object.value(QStringLiteral("error")).toString();
            return {};
        }

        for (const QString& key : {QStringLiteral("projects"), QStringLiteral("results"), QStringLiteral("items")})
        {
            if (object.value(key).isArray())
            {
                return object.value(key).toArray();
            }
        }
    }

    errorMessage = QStringLiteral("Unexpected response from board API.");
    return {};
}

} // namespace

BoardDownloaderDialog::BoardDownloaderDialog(QWidget* parent) : QDialog(parent)
{
    this->setupUi(this);
    this->setWindowIcon(QIcon::fromTheme("download-cloud-line", QIcon(":Resource/RMG.png")));
    this->networkManager = new QNetworkAccessManager(this);
    this->searchDebounceTimer = new QTimer(this);
    this->searchDebounceTimer->setSingleShot(true);
    this->searchDebounceTimer->setInterval(kSearchDebounceMs);
    connect(this->searchDebounceTimer, &QTimer::timeout, this, &BoardDownloaderDialog::applyLocalFilter);

    this->applyBrowserStyle();
    this->loadCatalogPage();
}

BoardDownloaderDialog::~BoardDownloaderDialog(void)
{
    this->abortActiveRequests();
}

void BoardDownloaderDialog::applyBrowserStyle(void)
{
    this->searchLineEdit->setMinimumHeight(34);
    this->gameFilterComboBox->setSizePolicy(QSizePolicy::Maximum, QSizePolicy::Fixed);
    this->sortComboBox->setSizePolicy(QSizePolicy::Maximum, QSizePolicy::Fixed);
    this->directionComboBox->setSizePolicy(QSizePolicy::Maximum, QSizePolicy::Fixed);
    this->searchButton->setSizePolicy(QSizePolicy::Maximum, QSizePolicy::Fixed);
    this->statusLabel->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Preferred);
    this->statusLabel->setAlignment(Qt::AlignLeft | Qt::AlignVCenter);
    this->sortLabel->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    this->resultsListWidget->setIconSize(QSize(88, 88));
    this->resultsListWidget->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    this->resultsListWidget->setSelectionMode(QAbstractItemView::NoSelection);
    this->resultsListWidget->viewport()->setAutoFillBackground(true);

    for (QPushButton* button : this->findChildren<QPushButton*>())
    {
        button->setAutoDefault(false);
        button->setDefault(false);
    }

    const QColor accent = boardUiAccentColor(this);
    this->setStyleSheet(QStringLiteral(R"(
        QListWidget {
            background: palette(base);
            outline: none;
            padding: 0px;
        }
        QListWidget::item {
            background: palette(base);
            color: palette(text);
            margin: 0px;
            padding: 0px;
        }
        QListWidget::item:hover { background: palette(midlight); }
        QListWidget::item:selected {
            background: palette(midlight);
            color: palette(text);
        }
        #boardProjectCard {
            background: transparent;
            border-bottom: 1px solid palette(mid);
            color: palette(window-text);
        }
        #boardCardIcon {
            background: palette(button);
            color: palette(mid);
            border-radius: 4px;
        }
        #boardCardTitle {
            color: %1;
            font-weight: 700;
            font-size: 15px;
        }
        #boardCardAuthor { color: palette(window-text); }
        #boardCardDescription { color: palette(window-text); }
        #boardCardStats { color: palette(window-text); }
        #boardCardChip {
            background: palette(button);
            color: palette(button-text);
            border: 1px solid palette(mid);
            border-radius: 3px;
            padding: 2px 8px;
        }
        #boardCardViewButton {
            background: %1;
            color: #ffffff;
            border: none;
            font-weight: 700;
        }
        #boardCardViewButton:hover { background: %2; }
        #boardCardViewButton:pressed { background: %3; }
        #boardCardViewButton:disabled { background: palette(mid); }
    )")
                            .arg(accent.name(), accent.lighter(115).name(), accent.darker(120).name()));
}

bool BoardDownloaderDialog::isStaleSession(quint64 sessionId) const
{
    return sessionId != this->loadSessionId;
}

bool BoardDownloaderDialog::isCanceledReply(QNetworkReply* reply) const
{
    return reply != nullptr && reply->error() == QNetworkReply::OperationCanceledError;
}

void BoardDownloaderDialog::abortReply(QNetworkReply*& reply)
{
    if (reply == nullptr)
    {
        return;
    }

    QObject::disconnect(reply, nullptr, this, nullptr);
    reply->abort();
    reply->deleteLater();
    reply = nullptr;
}

void BoardDownloaderDialog::abortPendingReplies(void)
{
    const QSet<QNetworkReply*> replies = this->pendingReplies;
    this->pendingReplies.clear();
    for (QNetworkReply* reply : replies)
    {
        if (reply == nullptr)
        {
            continue;
        }
        QObject::disconnect(reply, nullptr, this, nullptr);
        reply->abort();
        reply->deleteLater();
    }
}

void BoardDownloaderDialog::abortActiveRequests(void)
{
    this->abortReply(this->projectListReply);
    this->abortPendingReplies();
    this->inFlightEnrichment = 0;
}

void BoardDownloaderDialog::setListLoading(bool loading)
{
    this->searchButton->setEnabled(!loading);
    this->gameFilterComboBox->setEnabled(!loading);
    this->sortComboBox->setEnabled(!loading);
    this->directionComboBox->setEnabled(!loading);
    this->updatePaginationControls(loading);
}

int BoardDownloaderDialog::selectedSortBy(void) const
{
    return this->sortComboBox->currentIndex() + 1;
}

int BoardDownloaderDialog::selectedDirection(void) const
{
    return this->directionComboBox->currentIndex() + 1;
}

int BoardDownloaderDialog::selectedGameId(void) const
{
    return this->gameFilterComboBox->currentIndex();
}

void BoardDownloaderDialog::loadCatalogPage(void)
{
    QUrl url(boardDownloaderApiBaseUrl() + QStringLiteral("/project/top"));
    QUrlQuery query;
    query.addQueryItem(QStringLiteral("max"), QString::number(boardDownloaderDefaultPageSize()));
    query.addQueryItem(QStringLiteral("offset"), QString::number(this->listOffset));
    query.addQueryItem(QStringLiteral("sortBy"), QString::number(this->selectedSortBy()));
    query.addQueryItem(QStringLiteral("direction"), QString::number(this->selectedDirection()));

    const int gameId = this->selectedGameId();
    if (gameId > 0)
    {
        query.addQueryItem(QStringLiteral("game"), QString::number(gameId));
    }
    url.setQuery(query);

    this->beginProjectListRequest(url, QStringLiteral("Loading boards…"));
}

void BoardDownloaderDialog::beginProjectListRequest(const QUrl& url, const QString& loadingText)
{
    this->loadSessionId++;
    this->abortActiveRequests();

    this->projects.clear();
    this->enrichmentQueue.clear();
    this->enrichmentIndex = 0;
    this->inFlightEnrichment = 0;
    this->resultsListWidget->clear();
    this->setListLoading(true);
    this->statusLabel->setText(loadingText);

    const quint64 sessionId = this->loadSessionId;
    QNetworkRequest request(url);
    applyBoardDownloaderRequest(request);
    QNetworkReply* reply = this->networkManager->get(request);
    this->projectListReply = reply;
    connect(reply, &QNetworkReply::finished, this, [this, sessionId, reply]() {
        this->handleProjectListReply(reply, sessionId);
    });
}

void BoardDownloaderDialog::handleProjectListReply(QNetworkReply* reply, quint64 sessionId)
{
    this->setListLoading(false);

    if (reply == nullptr || this->isStaleSession(sessionId))
    {
        if (this->projectListReply == reply)
        {
            this->projectListReply = nullptr;
        }
        if (reply != nullptr)
        {
            reply->deleteLater();
        }
        return;
    }

    if (reply->error() != QNetworkReply::NoError)
    {
        if (!this->isCanceledReply(reply))
        {
            QtMessageBox::Error(this, QStringLiteral("Failed to load boards"), reply->errorString());
            this->statusLabel->setText(QStringLiteral("Failed to load boards."));
        }
        this->projectListReply = nullptr;
        reply->deleteLater();
        return;
    }

    QString apiError;
    const QJsonDocument document = QJsonDocument::fromJson(reply->readAll());
    const QJsonArray results = projectListResultsFromDocument(document, apiError);
    this->projectListReply = nullptr;
    reply->deleteLater();

    if (!apiError.isEmpty())
    {
        this->lastPageResultCount = 0;
        this->updatePaginationControls();
        this->statusLabel->setText(apiError);
        return;
    }

    if (results.isEmpty())
    {
        this->lastPageResultCount = 0;
        this->updatePaginationControls();
        this->statusLabel->setText(QStringLiteral("No projects found."));
        return;
    }

    this->ingestProjectList(results, sessionId);
}

void BoardDownloaderDialog::ingestProjectList(const QJsonArray& results, quint64 sessionId)
{
    if (this->isStaleSession(sessionId))
    {
        return;
    }

    this->lastPageResultCount = results.size();
    int apiIndex = 0;
    for (const QJsonValue& value : results)
    {
        const QJsonObject project = value.toObject();
        const int projectId = project.contains(QStringLiteral("projectId"))
                                  ? project.value(QStringLiteral("projectId")).toInt()
                                  : project.value(QStringLiteral("id")).toInt();
        if (projectId <= 0)
        {
            continue;
        }

        ProjectEntry entry;
        entry.projectId = projectId;
        entry.apiIndex = apiIndex++;
        entry.name = project.value(QStringLiteral("name")).toString();
        entry.author = jsonString(project, {QStringLiteral("author"), QStringLiteral("creator")});
        entry.theme = project.value(QStringLiteral("theme")).toString();
        entry.description = project.value(QStringLiteral("description")).toString();
        entry.gameId = gameIdFromJson(project);
        if (entry.gameId <= 0 && this->selectedGameId() > 0)
        {
            entry.gameId = this->selectedGameId();
        }
        entry.rating = jsonInt(project, {QStringLiteral("rating"), QStringLiteral("score"), QStringLiteral("difficulty")});
        entry.downloads = jsonInt(project, {QStringLiteral("downloads"), QStringLiteral("downloadCount"), QStringLiteral("download_count")});
        entry.releasedAt = jsonString(project, {QStringLiteral("release_date"), QStringLiteral("releasedAt"), QStringLiteral("creation_date")});
        entry.updatedAt = jsonString(project, {QStringLiteral("updated_at"), QStringLiteral("last_updated"), QStringLiteral("updated")});
        entry.customEvents = jsonFlag(project, {QStringLiteral("custom_events"), QStringLiteral("customEvents")});
        entry.customMusic = jsonFlag(project, {QStringLiteral("custom_music"), QStringLiteral("customMusic")});
        entry.revealed = true;
        this->projects.push_back(entry);
        this->enrichmentQueue.push_back(projectId);
    }

    this->updatePaginationControls();
    this->refreshResultsList();
    this->startBackgroundEnrichment();
}

void BoardDownloaderDialog::startBackgroundEnrichment(void)
{
    this->enrichmentIndex = 0;
    this->inFlightEnrichment = 0;
    this->pumpEnrichment();
}

void BoardDownloaderDialog::pumpEnrichment(void)
{
    const quint64 sessionId = this->loadSessionId;
    while (this->inFlightEnrichment < kMaxParallelEnrichment &&
           this->enrichmentIndex < this->enrichmentQueue.size())
    {
        const int projectId = this->enrichmentQueue.at(this->enrichmentIndex++);
        ProjectEntry* entry = this->findProjectEntry(projectId);
        if (entry == nullptr)
        {
            continue;
        }

        this->inFlightEnrichment++;
        if (!entry->hasDetails)
        {
            this->fetchProjectDetails(projectId, sessionId);
        }
        else if (!entry->iconLoaded)
        {
            this->fetchProjectIcon(projectId, sessionId);
        }
        else
        {
            this->inFlightEnrichment--;
        }
    }

    this->updateStatusLabel();
}

void BoardDownloaderDialog::trackReply(QNetworkReply* reply)
{
    if (reply != nullptr)
    {
        this->pendingReplies.insert(reply);
    }
}

void BoardDownloaderDialog::finishTrackedReply(QNetworkReply* reply)
{
    this->pendingReplies.remove(reply);
    if (reply != nullptr)
    {
        reply->deleteLater();
    }
}

BoardDownloaderDialog::ProjectEntry* BoardDownloaderDialog::findProjectEntry(int projectId)
{
    for (ProjectEntry& entry : this->projects)
    {
        if (entry.projectId == projectId)
        {
            return &entry;
        }
    }

    return nullptr;
}

const BoardDownloaderDialog::ProjectEntry* BoardDownloaderDialog::findProjectEntry(int projectId) const
{
    for (const ProjectEntry& entry : this->projects)
    {
        if (entry.projectId == projectId)
        {
            return &entry;
        }
    }

    return nullptr;
}

QListWidgetItem* BoardDownloaderDialog::findListItem(int projectId) const
{
    for (int row = 0; row < this->resultsListWidget->count(); row++)
    {
        QListWidgetItem* item = this->resultsListWidget->item(row);
        if (item != nullptr && item->data(kProjectIdRole).toInt() == projectId)
        {
            return item;
        }
    }

    return nullptr;
}

void BoardDownloaderDialog::fetchProjectDetails(int projectId, quint64 sessionId)
{
    const QUrl url(boardDownloaderApiBaseUrl() + QStringLiteral("/project/%1").arg(projectId));
    QNetworkRequest request(url);
    applyBoardDownloaderRequest(request);

    QNetworkReply* reply = this->networkManager->get(request);
    this->trackReply(reply);
    connect(reply, &QNetworkReply::finished, this, [this, sessionId, projectId, reply]() {
        this->handleProjectDetailsReply(reply, projectId, sessionId);
    });
}

void BoardDownloaderDialog::handleProjectDetailsReply(QNetworkReply* reply, int projectId, quint64 sessionId)
{
    QJsonObject details;
    if (reply != nullptr && reply->error() == QNetworkReply::NoError)
    {
        details = QJsonDocument::fromJson(reply->readAll()).object();
    }
    this->finishTrackedReply(reply);

    if (this->isStaleSession(sessionId))
    {
        return;
    }

    ProjectEntry* entry = this->findProjectEntry(projectId);
    if (entry != nullptr)
    {
        this->applyDetailsToEntry(*entry, details);
        this->updateListItem(*entry);
        this->fetchProjectIcon(projectId, sessionId);
        return;
    }

    this->finishEnrichmentRequest();
}

void BoardDownloaderDialog::applyDetailsToEntry(ProjectEntry& entry, const QJsonObject& details)
{
    const QJsonObject normalized = normalizeProjectDetails(details, entry.name, entry.gameId, entry.author);
    entry.details = normalized;
    entry.hasDetails = true;
    entry.name = normalized.value(QStringLiteral("name")).toString(entry.name);
    entry.author = normalized.value(QStringLiteral("author")).toString(entry.author);
    entry.theme = normalized.value(QStringLiteral("theme")).toString(entry.theme);
    entry.description = normalized.value(QStringLiteral("description")).toString(entry.description);
    entry.gameId = gameIdFromJson(normalized);
    entry.rating = jsonInt(normalized, {QStringLiteral("rating"), QStringLiteral("score"), QStringLiteral("difficulty")});
    entry.downloads = jsonInt(normalized, {QStringLiteral("downloads"), QStringLiteral("downloadCount"), QStringLiteral("download_count")});
    entry.releasedAt = jsonString(normalized, {QStringLiteral("release_date"), QStringLiteral("creation_date")});
    entry.updatedAt = jsonString(normalized, {QStringLiteral("updated_at"), QStringLiteral("last_updated"), QStringLiteral("creation_date")});
    entry.customEvents = jsonFlag(normalized, {QStringLiteral("custom_events"), QStringLiteral("customEvents")});
    entry.customMusic = jsonFlag(normalized, {QStringLiteral("custom_music"), QStringLiteral("customMusic")});
}

void BoardDownloaderDialog::fetchProjectIcon(int projectId, quint64 sessionId)
{
    QNetworkRequest request(projectIconUrl(projectId));
    applyBoardDownloaderRequest(request);

    QNetworkReply* reply = this->networkManager->get(request);
    this->trackReply(reply);
    connect(reply, &QNetworkReply::finished, this, [this, sessionId, projectId, reply]() {
        this->handleProjectIconReply(reply, projectId, sessionId);
    });
}

void BoardDownloaderDialog::handleProjectIconReply(QNetworkReply* reply, int projectId, quint64 sessionId)
{
    QPixmap icon;
    if (reply != nullptr && reply->error() == QNetworkReply::NoError)
    {
        icon.loadFromData(reply->readAll());
    }
    this->finishTrackedReply(reply);

    if (this->isStaleSession(sessionId))
    {
        return;
    }

    ProjectEntry* entry = this->findProjectEntry(projectId);
    if (entry != nullptr)
    {
        entry->icon = icon;
        entry->iconLoaded = true;
        this->updateListItem(*entry);
    }

    this->finishEnrichmentRequest();
}

void BoardDownloaderDialog::finishEnrichmentRequest(void)
{
    if (this->inFlightEnrichment > 0)
    {
        this->inFlightEnrichment--;
    }
    this->pumpEnrichment();
}

int BoardDownloaderDialog::resolvedGameId(const ProjectEntry& entry) const
{
    return entry.gameId > 0 ? entry.gameId : gameIdFromJson(entry.details);
}

bool BoardDownloaderDialog::passesGameFilter(const ProjectEntry& entry) const
{
    const int filterGameId = this->selectedGameId();
    if (filterGameId == 0)
    {
        return true;
    }

    const int gameId = this->resolvedGameId(entry);
    return gameId == 0 || gameId == filterGameId;
}

bool BoardDownloaderDialog::passesSearchFilter(const ProjectEntry& entry) const
{
    if (this->currentSearchTerm.isEmpty())
    {
        return true;
    }

    const QString haystack = QStringList{
        entry.name,
        entry.author,
        entry.theme,
        entry.description,
        marioPartyTargetLabel(marioPartyTargetFromGameId(this->resolvedGameId(entry))),
    }.join(QLatin1Char(' '));

    return haystack.contains(this->currentSearchTerm, Qt::CaseInsensitive);
}

bool BoardDownloaderDialog::passesVisibleFilters(const ProjectEntry& entry) const
{
    return entry.revealed && this->passesGameFilter(entry) && this->passesSearchFilter(entry);
}

bool BoardDownloaderDialog::catalogLessThan(const ProjectEntry& left, const ProjectEntry& right) const
{
    const int sortBy = this->selectedSortBy();
    const bool ascending = this->selectedDirection() == static_cast<int>(BoardCatalogDirection::Ascending);
    int cmp = 0;

    if (sortBy == static_cast<int>(BoardCatalogSort::Alphabetical))
    {
        cmp = QString::localeAwareCompare(left.name, right.name);
        if (cmp == 0)
        {
            cmp = QString::localeAwareCompare(left.author, right.author);
        }
    }
    else
    {
        qint64 leftKey = 0;
        qint64 rightKey = 0;
        if (sortBy == static_cast<int>(BoardCatalogSort::Rating))
        {
            leftKey = left.rating;
            rightKey = right.rating;
        }
        else if (sortBy == static_cast<int>(BoardCatalogSort::Downloads))
        {
            leftKey = left.downloads;
            rightKey = right.downloads;
        }
        else if (sortBy == static_cast<int>(BoardCatalogSort::ReleaseDate))
        {
            leftKey = boardDateSortKey(left.releasedAt.isEmpty() ? left.updatedAt : left.releasedAt);
            rightKey = boardDateSortKey(right.releasedAt.isEmpty() ? right.updatedAt : right.releasedAt);
        }
        else
        {
            leftKey = boardDateSortKey(left.updatedAt.isEmpty() ? left.releasedAt : left.updatedAt);
            rightKey = boardDateSortKey(right.updatedAt.isEmpty() ? right.releasedAt : right.updatedAt);
        }

        if (leftKey < rightKey)
        {
            cmp = -1;
        }
        else if (leftKey > rightKey)
        {
            cmp = 1;
        }
    }

    if (cmp == 0)
    {
        return left.apiIndex < right.apiIndex;
    }

    return ascending ? cmp < 0 : cmp > 0;
}

QList<const BoardDownloaderDialog::ProjectEntry*> BoardDownloaderDialog::visibleProjects(void) const
{
    QList<const ProjectEntry*> visible;
    visible.reserve(this->projects.size());
    for (const ProjectEntry& entry : this->projects)
    {
        if (this->passesVisibleFilters(entry))
        {
            visible.push_back(&entry);
        }
    }

    std::sort(visible.begin(), visible.end(), [this](const ProjectEntry* left, const ProjectEntry* right) {
        return this->catalogLessThan(*left, *right);
    });
    return visible;
}

BoardCardData BoardDownloaderDialog::toCardData(const ProjectEntry& entry) const
{
    BoardCardData data;
    data.projectId = entry.projectId;
    data.rating = entry.rating;
    data.downloads = entry.downloads;
    data.name = entry.name;
    data.author = entry.author;
    data.description = entry.description;
    data.theme = entry.theme;
    data.gameLabel = marioPartyTargetLabel(marioPartyTargetFromGameId(this->resolvedGameId(entry)));
    if (data.gameLabel == QStringLiteral("Unknown"))
    {
        data.gameLabel.clear();
    }
    data.dateLabel = formatBoardDate(entry.releasedAt.isEmpty() ? entry.updatedAt : entry.releasedAt);
    data.customEvents = entry.customEvents;
    data.customMusic = entry.customMusic;
    data.icon = entry.icon;
    return data;
}

BoardProjectCardWidget* BoardDownloaderDialog::cardForItem(QListWidgetItem* item) const
{
    if (item == nullptr)
    {
        return nullptr;
    }
    return qobject_cast<BoardProjectCardWidget*>(this->resultsListWidget->itemWidget(item));
}

void BoardDownloaderDialog::bindCard(QListWidgetItem* item, const ProjectEntry& entry)
{
    auto* card = this->cardForItem(item);
    if (card == nullptr)
    {
        card = new BoardProjectCardWidget(this->resultsListWidget);
        connect(card, &BoardProjectCardWidget::viewClicked, this, &BoardDownloaderDialog::openProjectDetails);
        this->resultsListWidget->setItemWidget(item, card);
    }
    card->setData(this->toCardData(entry));
    item->setSizeHint(QSize(this->resultsListWidget->viewport()->width(), 112));
}

void BoardDownloaderDialog::updateListItem(const ProjectEntry& entry)
{
    if (!this->passesVisibleFilters(entry))
    {
        QListWidgetItem* existingItem = this->findListItem(entry.projectId);
        if (existingItem != nullptr)
        {
            delete this->resultsListWidget->takeItem(this->resultsListWidget->row(existingItem));
        }
        this->updateStatusLabel();
        return;
    }

    QListWidgetItem* item = this->findListItem(entry.projectId);
    if (item == nullptr)
    {
        this->refreshResultsList();
        return;
    }

    this->bindCard(item, entry);
}

void BoardDownloaderDialog::refreshResultsList(void)
{
    const int selectedProjectId = this->resultsListWidget->currentItem() != nullptr
                                      ? this->resultsListWidget->currentItem()->data(kProjectIdRole).toInt()
                                      : -1;

    const QList<const ProjectEntry*> visible = this->visibleProjects();
    QSignalBlocker blocker(this->resultsListWidget);
    this->resultsListWidget->clear();

    for (const ProjectEntry* entry : visible)
    {
        auto* item = new QListWidgetItem();
        item->setData(kProjectIdRole, entry->projectId);
        this->resultsListWidget->addItem(item);
        this->bindCard(item, *entry);
        if (entry->projectId == selectedProjectId)
        {
            this->resultsListWidget->setCurrentItem(item);
        }
    }

    this->updateStatusLabel();
}

void BoardDownloaderDialog::updatePaginationControls(bool loading)
{
    const int pageSize = boardDownloaderDefaultPageSize();
    const int pageNumber = this->listOffset / pageSize + 1;
    if (this->lastPageResultCount > 0)
    {
        this->paginationLabel->setText(QStringLiteral("Page %1  ·  %2–%3")
                                           .arg(pageNumber)
                                           .arg(this->listOffset + 1)
                                           .arg(this->listOffset + this->lastPageResultCount));
    }
    else
    {
        this->paginationLabel->setText(QStringLiteral("Page %1").arg(pageNumber));
    }

    const bool filtering = !this->currentSearchTerm.isEmpty();
    this->prevPageButton->setEnabled(!loading && !filtering && this->listOffset > 0);
    this->nextPageButton->setEnabled(!loading && !filtering && this->lastPageResultCount >= pageSize);
}

void BoardDownloaderDialog::updateStatusLabel(void)
{
    const int visibleCount = this->visibleProjects().size();
    QString status = QStringLiteral("%1 boards found").arg(visibleCount);
    if (!this->currentSearchTerm.isEmpty())
    {
        status += QStringLiteral("  ·  local filter");
    }
    if (this->inFlightEnrichment > 0 || this->enrichmentIndex < this->enrichmentQueue.size())
    {
        const int remaining = this->enrichmentQueue.size() - this->enrichmentIndex + this->inFlightEnrichment;
        status += QStringLiteral("  ·  updating %1").arg(remaining);
    }
    this->statusLabel->setText(status);
}

void BoardDownloaderDialog::openProjectDetails(int projectId)
{
    if (this->detailsDialogOpen || projectId <= 0)
    {
        return;
    }

    ProjectEntry* entry = this->findProjectEntry(projectId);
    if (entry == nullptr)
    {
        return;
    }

    QJsonObject details = entry->hasDetails
                              ? entry->details
                              : QJsonObject{
                                    {QStringLiteral("name"), entry->name},
                                    {QStringLiteral("author"), entry->author},
                                    {QStringLiteral("description"), QStringLiteral("No description available")},
                                };
    details.insert(QStringLiteral("name"),
                   details.value(QStringLiteral("name")).toString(entry->name));
    details.insert(QStringLiteral("author"),
                   entry->author.isEmpty() ? details.value(QStringLiteral("author")).toString() : entry->author);
    if (entry->gameId > 0)
    {
        details.insert(QStringLiteral("gameId"), entry->gameId);
    }
    if (!entry->theme.isEmpty())
    {
        details.insert(QStringLiteral("theme"), entry->theme);
    }

    this->detailsDialogOpen = true;
    BoardDownloaderDetailDialog dialog(this, projectId, details, entry->icon);
    connect(&dialog, &BoardDownloaderDetailDialog::romPatched, this, &BoardDownloaderDialog::on_romPatched);
    dialog.exec();
    QTimer::singleShot(400, this, [this]() { this->detailsDialogOpen = false; });
}

void BoardDownloaderDialog::scheduleLocalFilter(void)
{
    this->searchDebounceTimer->start();
}

void BoardDownloaderDialog::applyLocalFilter(void)
{
    this->currentSearchTerm = this->searchLineEdit->text().trimmed();
    this->refreshResultsList();
    this->updatePaginationControls();
}

void BoardDownloaderDialog::reloadCatalogFromFilters(void)
{
    if (this->suppressCatalogReload)
    {
        this->refreshResultsList();
        return;
    }

    this->listOffset = 0;
    this->loadCatalogPage();
}

void BoardDownloaderDialog::on_searchButton_clicked(void)
{
    this->listOffset = 0;
    this->loadCatalogPage();
}

void BoardDownloaderDialog::on_searchLineEdit_returnPressed(void)
{
    this->searchDebounceTimer->stop();
    this->applyLocalFilter();
}

void BoardDownloaderDialog::on_searchLineEdit_textChanged(const QString& text)
{
    Q_UNUSED(text);
    this->scheduleLocalFilter();
}

void BoardDownloaderDialog::on_prevPageButton_clicked(void)
{
    const int pageSize = boardDownloaderDefaultPageSize();
    if (this->listOffset < pageSize)
    {
        return;
    }

    this->listOffset -= pageSize;
    this->loadCatalogPage();
}

void BoardDownloaderDialog::on_nextPageButton_clicked(void)
{
    this->listOffset += boardDownloaderDefaultPageSize();
    this->loadCatalogPage();
}

void BoardDownloaderDialog::on_gameFilterComboBox_currentIndexChanged(int index)
{
    Q_UNUSED(index);
    this->reloadCatalogFromFilters();
}

void BoardDownloaderDialog::on_sortComboBox_currentIndexChanged(int index)
{
    Q_UNUSED(index);
    if (this->currentSearchTerm.isEmpty())
    {
        this->reloadCatalogFromFilters();
        return;
    }

    this->refreshResultsList();
}

void BoardDownloaderDialog::on_directionComboBox_currentIndexChanged(int index)
{
    Q_UNUSED(index);
    if (this->currentSearchTerm.isEmpty())
    {
        this->reloadCatalogFromFilters();
        return;
    }

    this->refreshResultsList();
}

void BoardDownloaderDialog::on_resultsListWidget_itemClicked(QListWidgetItem* item)
{
    if (item == nullptr)
    {
        return;
    }
    this->openProjectDetails(item->data(kProjectIdRole).toInt());
}

void BoardDownloaderDialog::on_resultsListWidget_itemDoubleClicked(void)
{
    QListWidgetItem* item = this->resultsListWidget->currentItem();
    if (item == nullptr)
    {
        return;
    }

    this->openProjectDetails(item->data(kProjectIdRole).toInt());
}

void BoardDownloaderDialog::on_uploadJsonButton_clicked(void)
{
    const QString boardFilePath = QFileDialog::getOpenFileName(
        this,
        QStringLiteral("Upload Board JSON"),
        QString(),
        QStringLiteral("JSON Files (*.json);;All Files (*)"));
    if (boardFilePath.isEmpty())
    {
        return;
    }

    QString boardName = QFileInfo(boardFilePath).completeBaseName();
    MarioPartyTarget target = MarioPartyTarget::Unknown;

    QFile boardFile(boardFilePath);
    if (boardFile.open(QIODevice::ReadOnly))
    {
        const QJsonObject boardObject = QJsonDocument::fromJson(boardFile.readAll()).object();
        boardFile.close();

        if (!boardObject.isEmpty())
        {
            target = marioPartyTargetFromGameId(gameIdFromJson(boardObject));
            const QString jsonName = boardObject.value(QStringLiteral("name")).toString();
            if (!jsonName.isEmpty())
            {
                boardName = jsonName;
            }
        }
    }

    if (target == MarioPartyTarget::Unknown)
    {
        const QStringList games = {
            marioPartyTargetLabel(MarioPartyTarget::MarioParty1),
            marioPartyTargetLabel(MarioPartyTarget::MarioParty2),
            marioPartyTargetLabel(MarioPartyTarget::MarioParty3),
        };

        bool ok = false;
        const QString choice = QInputDialog::getItem(
            this,
            QStringLiteral("Select Target Game"),
            QStringLiteral("Which Mario Party game is this board for?"),
            games,
            0,
            false,
            &ok);
        if (!ok || choice.isEmpty())
        {
            return;
        }

        if (choice == games.at(1))
        {
            target = MarioPartyTarget::MarioParty2;
        }
        else if (choice == games.at(2))
        {
            target = MarioPartyTarget::MarioParty3;
        }
        else
        {
            target = MarioPartyTarget::MarioParty1;
        }
    }

    const std::optional<MarioPartyRomMatch> romMatch = findBestMarioPartyRom(target);
    QString romFilePath;
    if (romMatch.has_value())
    {
        romFilePath = romMatch->path;
    }
    else
    {
        romFilePath = QFileDialog::getOpenFileName(
            this,
            QStringLiteral("Select Base ROM"),
            QString::fromStdString(CoreSettingsGetStringValue(SettingsID::RomBrowser_Directory)),
            QStringLiteral("Nintendo 64 ROM (*.z64 *.n64 *.v64 *.zip *.7z);;All Files (*)"));
    }

    if (romFilePath.isEmpty())
    {
        return;
    }

    const QString romDirectory = QString::fromStdString(CoreSettingsGetStringValue(SettingsID::RomBrowser_Directory));
    const QString defaultOutputName = sanitizeBoardFileName(boardName) + QStringLiteral(" (patched).z64");
    const QString defaultOutputPath = QDir(romDirectory).filePath(defaultOutputName);

    QString outputFilePath = QFileDialog::getSaveFileName(
        this,
        QStringLiteral("Save Patched ROM"),
        defaultOutputPath,
        QStringLiteral("Patched ROM (*.z64);;All Files (*)"));
    if (outputFilePath.isEmpty())
    {
        return;
    }

    if (!outputFilePath.endsWith(QStringLiteral(".z64"), Qt::CaseInsensitive))
    {
        outputFilePath += QStringLiteral(".z64");
    }

    if (!patchMarioPartyBoardRom(this, boardFilePath, romFilePath, outputFilePath))
    {
        return;
    }

    QtMessageBox::Info(this,
                       QStringLiteral("Patched ROM saved successfully"),
                       romMatch.has_value()
                           ? QStringLiteral("Used %1 from your ROM directory.").arg(romMatch->goodName)
                           : QString());
    this->on_romPatched();
}

void BoardDownloaderDialog::on_romPatched(void)
{
    this->emit romListRefreshRequested();
}
