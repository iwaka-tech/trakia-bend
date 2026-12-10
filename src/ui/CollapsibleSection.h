#pragma once

#include <QWidget>

class QToolButton;
class QVBoxLayout;

// Сгъваем панел: заглавие със стрелка + съдържание, което се показва/скрива.
class CollapsibleSection : public QWidget
{
    Q_OBJECT

public:
    explicit CollapsibleSection(const QString &title, QWidget *parent = nullptr);

    void setContentWidget(QWidget *content);
    void setTitle(const QString &title);
    bool isExpanded() const;

public slots:
    void setExpanded(bool expanded);

signals:
    void expandedChanged(bool expanded);

private:
    QToolButton *m_toggle = nullptr;
    QVBoxLayout *m_layout = nullptr;
    QWidget *m_content = nullptr;
};
