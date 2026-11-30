/*
 * Rosalie's Mupen GUI - https://github.com/Rosalie241/RMG
 *  Copyright (C) 2020-2026 Rosalie Wanders <rosalie@mailbox.org>
 *
 *  This program is free software: you can redistribute it and/or modify
 *  it under the terms of the GNU General Public License version 3.
 *  You should have received a copy of the GNU General Public License
 *  along with this program. If not, see <https://www.gnu.org/licenses/>.
 */
#ifndef BOARDDOWNLOADERDIALOG_HPP
#define BOARDDOWNLOADERDIALOG_HPP

#include <QDialog>
#include <QJsonArray>
#include <QJsonObject>
#include <QListWidgetItem>
#include <QNetworkReply>
#include <QPixmap>
#include <QSet>
#include <QTimer>

#include "BoardProjectCardWidget.hpp"
#include "ui_BoardDownloaderDialog.h"

namespace UserInterface
{
namespace Dialog
{

class BoardDownloaderDialog : public QDialog, private Ui::BoardDownloaderDialog
{
    Q_OBJECT

  public:
    explicit BoardDownloaderDialog(QWidget* parent = nullptr);
    ~BoardDownloaderDialog(void) override;

  signals:
    void romListRefreshRequested(void);

  private:
    struct ProjectEntry
    {
        int projectId = 0;
        int gameId = 0;
        int apiIndex = 0;
        int rating = 0;
        int downloads = 0;
        QString name;
        QString author;
        QString theme;
        QString description;
        QString releasedAt;
        QString updatedAt;
        QJsonObject details;
        QPixmap icon;
        bool customEvents = false;
        bool customMusic = false;
        bool hasDetails = false;
        bool iconLoaded = false;
        bool revealed = false;
    };

    QNetworkAccessManager* networkManager = nullptr;
    QNetworkReply* projectListReply = nullptr;
    QSet<QNetworkReply*> pendingReplies;
    QList<ProjectEntry> projects;
    QList<int> enrichmentQueue;
    int enrichmentIndex = 0;
    int inFlightEnrichment = 0;
    quint64 loadSessionId = 0;
    QString currentSearchTerm;
    int listOffset = 0;
    int lastPageResultCount = 0;
    QTimer* searchDebounceTimer = nullptr;
    bool suppressCatalogReload = false;
    bool detailsDialogOpen = false;

    bool isStaleSession(quint64 sessionId) const;
    bool isCanceledReply(QNetworkReply* reply) const;
    void abortReply(QNetworkReply*& reply);
    void abortPendingReplies(void);
    void abortActiveRequests(void);
    void setListLoading(bool loading);
    void applyBrowserStyle(void);
    int selectedSortBy(void) const;
    int selectedDirection(void) const;
    int selectedGameId(void) const;
    void loadCatalogPage(void);
    void beginProjectListRequest(const QUrl& url, const QString& loadingText);
    void handleProjectListReply(QNetworkReply* reply, quint64 sessionId);
    void ingestProjectList(const QJsonArray& results, quint64 sessionId);
    void startBackgroundEnrichment(void);
    void pumpEnrichment(void);
    void trackReply(QNetworkReply* reply);
    void finishTrackedReply(QNetworkReply* reply);
    ProjectEntry* findProjectEntry(int projectId);
    const ProjectEntry* findProjectEntry(int projectId) const;
    QListWidgetItem* findListItem(int projectId) const;
    void fetchProjectDetails(int projectId, quint64 sessionId);
    void handleProjectDetailsReply(QNetworkReply* reply, int projectId, quint64 sessionId);
    void applyDetailsToEntry(ProjectEntry& entry, const QJsonObject& details);
    void fetchProjectIcon(int projectId, quint64 sessionId);
    void handleProjectIconReply(QNetworkReply* reply, int projectId, quint64 sessionId);
    void finishEnrichmentRequest(void);
    int resolvedGameId(const ProjectEntry& entry) const;
    bool passesGameFilter(const ProjectEntry& entry) const;
    bool passesSearchFilter(const ProjectEntry& entry) const;
    bool passesVisibleFilters(const ProjectEntry& entry) const;
    bool catalogLessThan(const ProjectEntry& left, const ProjectEntry& right) const;
    QList<const ProjectEntry*> visibleProjects(void) const;
    BoardCardData toCardData(const ProjectEntry& entry) const;
    BoardProjectCardWidget* cardForItem(QListWidgetItem* item) const;
    void bindCard(QListWidgetItem* item, const ProjectEntry& entry);
    void updateListItem(const ProjectEntry& entry);
    void refreshResultsList(void);
    void updateStatusLabel(void);
    void updatePaginationControls(bool loading = false);
    void openProjectDetails(int projectId);
    void scheduleLocalFilter(void);
    void applyLocalFilter(void);
    void reloadCatalogFromFilters(void);

  private slots:
    void on_searchButton_clicked(void);
    void on_searchLineEdit_returnPressed(void);
    void on_searchLineEdit_textChanged(const QString& text);
    void on_prevPageButton_clicked(void);
    void on_nextPageButton_clicked(void);
    void on_gameFilterComboBox_currentIndexChanged(int index);
    void on_sortComboBox_currentIndexChanged(int index);
    void on_directionComboBox_currentIndexChanged(int index);
    void on_resultsListWidget_itemClicked(QListWidgetItem* item);
    void on_resultsListWidget_itemDoubleClicked(void);
    void on_uploadJsonButton_clicked(void);
    void on_romPatched(void);
};

} // namespace Dialog
} // namespace UserInterface

#endif // BOARDDOWNLOADERDIALOG_HPP
