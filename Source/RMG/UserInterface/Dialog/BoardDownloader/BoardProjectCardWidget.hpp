/*
 * Rosalie's Mupen GUI - https://github.com/Rosalie241/RMG
 * Copyright (C) 2020-2026 Rosalie Wanders <rosalie@mailbox.org>
 */
#ifndef BOARDPROJECTCARDWIDGET_HPP
#define BOARDPROJECTCARDWIDGET_HPP

#include <QPixmap>
#include <QString>
#include <QWidget>

class QHBoxLayout;
class QLabel;
class QPushButton;

namespace UserInterface
{
namespace Dialog
{

struct BoardCardData
{
    int projectId = 0;
    int rating = 0;
    int downloads = 0;
    QString name;
    QString author;
    QString description;
    QString theme;
    QString gameLabel;
    QString dateLabel;
    bool customEvents = false;
    bool customMusic = false;
    QPixmap icon;
};

class BoardProjectCardWidget : public QWidget
{
    Q_OBJECT

  public:
    explicit BoardProjectCardWidget(QWidget* parent = nullptr);

    void setData(const BoardCardData& data);
    int projectId(void) const { return this->current.projectId; }

  signals:
    void viewClicked(int projectId);

  private:
    BoardCardData current;
    QLabel* iconLabel = nullptr;
    QLabel* titleLabel = nullptr;
    QLabel* authorLabel = nullptr;
    QLabel* descriptionLabel = nullptr;
    QHBoxLayout* tagsLayout = nullptr;
    QLabel* statsLabel = nullptr;
    QPushButton* viewButton = nullptr;
};

} // namespace Dialog
} // namespace UserInterface

#endif // BOARDPROJECTCARDWIDGET_HPP
