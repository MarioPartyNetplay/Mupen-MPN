/*
 * Rosalie's Mupen GUI - https://github.com/Rosalie241/RMG
 * Copyright (C) 2020-2026 Rosalie Wanders <rosalie@mailbox.org>
 */
#include "BoardProjectCardWidget.hpp"
#include "BoardDownloaderCommon.hpp"

#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QVBoxLayout>

namespace UserInterface
{
namespace Dialog
{

namespace
{

QString elideDescription(const QString& text)
{
    const QString collapsed = text.simplified();
    if (collapsed.size() <= 140)
    {
        return collapsed;
    }
    return collapsed.left(137) + QStringLiteral("…");
}

QLabel* makeChip(QWidget* parent, const QString& text)
{
    auto* chip = new QLabel(text, parent);
    chip->setObjectName(QStringLiteral("boardCardChip"));
    chip->setAttribute(Qt::WA_TransparentForMouseEvents);
    return chip;
}

} // namespace

BoardProjectCardWidget::BoardProjectCardWidget(QWidget* parent) : QWidget(parent)
{
    this->setObjectName(QStringLiteral("boardProjectCard"));
    this->setAttribute(Qt::WA_StyledBackground, true);
    this->setMinimumHeight(108);
    this->setCursor(Qt::PointingHandCursor);

    this->iconLabel = new QLabel(this);
    this->iconLabel->setObjectName(QStringLiteral("boardCardIcon"));
    this->iconLabel->setFixedSize(88, 88);
    this->iconLabel->setAlignment(Qt::AlignCenter);
    this->iconLabel->setScaledContents(true);
    this->iconLabel->setAttribute(Qt::WA_TransparentForMouseEvents);

    this->titleLabel = new QLabel(this);
    this->titleLabel->setObjectName(QStringLiteral("boardCardTitle"));
    this->titleLabel->setTextInteractionFlags(Qt::NoTextInteraction);
    this->titleLabel->setAttribute(Qt::WA_TransparentForMouseEvents);

    this->authorLabel = new QLabel(this);
    this->authorLabel->setObjectName(QStringLiteral("boardCardAuthor"));
    this->authorLabel->setAttribute(Qt::WA_TransparentForMouseEvents);

    this->descriptionLabel = new QLabel(this);
    this->descriptionLabel->setObjectName(QStringLiteral("boardCardDescription"));
    this->descriptionLabel->setWordWrap(false);
    this->descriptionLabel->setAttribute(Qt::WA_TransparentForMouseEvents);

    this->tagsLayout = new QHBoxLayout();
    this->tagsLayout->setContentsMargins(0, 0, 0, 0);
    this->tagsLayout->setSpacing(6);

    this->statsLabel = new QLabel(this);
    this->statsLabel->setObjectName(QStringLiteral("boardCardStats"));
    this->statsLabel->setAttribute(Qt::WA_TransparentForMouseEvents);

    this->viewButton = new QPushButton(QStringLiteral("View"), this);
    this->viewButton->setObjectName(QStringLiteral("boardCardViewButton"));
    this->viewButton->setCursor(Qt::PointingHandCursor);
    this->viewButton->setFixedSize(92, 36);
    connect(this->viewButton, &QPushButton::clicked, this, [this]() {
        emit viewClicked(this->current.projectId);
    });

    auto* titleRow = new QHBoxLayout();
    titleRow->setContentsMargins(0, 0, 0, 0);
    titleRow->setSpacing(8);
    titleRow->addWidget(this->titleLabel, 0, Qt::AlignVCenter);
    titleRow->addWidget(this->authorLabel, 0, Qt::AlignVCenter);
    titleRow->addStretch(1);

    auto* metaRow = new QHBoxLayout();
    metaRow->setContentsMargins(0, 0, 0, 0);
    metaRow->setSpacing(12);
    metaRow->addLayout(this->tagsLayout);
    metaRow->addStretch(1);
    metaRow->addWidget(this->statsLabel, 0, Qt::AlignVCenter);

    auto* textColumn = new QVBoxLayout();
    textColumn->setContentsMargins(0, 2, 0, 2);
    textColumn->setSpacing(4);
    textColumn->addLayout(titleRow);
    textColumn->addWidget(this->descriptionLabel);
    textColumn->addStretch(1);
    textColumn->addLayout(metaRow);

    auto* layout = new QHBoxLayout(this);
    layout->setContentsMargins(12, 10, 12, 10);
    layout->setSpacing(14);
    layout->addWidget(this->iconLabel, 0, Qt::AlignVCenter);
    layout->addLayout(textColumn, 1);
    layout->addWidget(this->viewButton, 0, Qt::AlignVCenter);
}

void BoardProjectCardWidget::setData(const BoardCardData& data)
{
    this->current = data;

    if (!data.icon.isNull())
    {
        this->iconLabel->setPixmap(data.icon.scaled(88, 88, Qt::KeepAspectRatioByExpanding, Qt::SmoothTransformation));
        this->iconLabel->setText(QString());
    }
    else
    {
        this->iconLabel->setPixmap(QPixmap());
        this->iconLabel->setText(QStringLiteral("Board"));
    }

    this->titleLabel->setText(data.name.isEmpty() ? QStringLiteral("Untitled board") : data.name);
    this->authorLabel->setText(data.author.isEmpty() ? QString() : QStringLiteral("by %1").arg(data.author));

    QString description = elideDescription(data.description);
    if (description.isEmpty())
    {
        description = QStringLiteral("No description yet.");
    }
    this->descriptionLabel->setText(description);

    while (QLayoutItem* item = this->tagsLayout->takeAt(0))
    {
        delete item->widget();
        delete item;
    }

    QStringList chips;
    if (!data.gameLabel.isEmpty())
    {
        chips << data.gameLabel;
    }
    if (!data.theme.isEmpty())
    {
        chips << data.theme;
    }
    if (data.customEvents)
    {
        chips << QStringLiteral("Custom Events");
    }
    if (data.customMusic)
    {
        chips << QStringLiteral("Custom Music");
    }
    for (const QString& chip : chips)
    {
        this->tagsLayout->addWidget(makeChip(this, chip));
    }

    QStringList stats;
    const QString stars = formatBoardRating(data.rating);
    if (!stars.isEmpty())
    {
        stats << stars;
    }
    if (data.downloads > 0)
    {
        stats << QStringLiteral("%1 downloads").arg(data.downloads);
    }
    if (!data.dateLabel.isEmpty())
    {
        stats << data.dateLabel;
    }
    this->statsLabel->setText(stats.join(QStringLiteral("   ·   ")));
}

} // namespace Dialog
} // namespace UserInterface
