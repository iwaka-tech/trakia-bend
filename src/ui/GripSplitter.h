#pragma once

#include <QColor>
#include <QSplitter>
#include <QSplitterHandle>

// Плъзгач (QSplitter) с видими дръжки: бледа линия по цялата дръжка (границата между частите) и в средата
// ѝ къса заоблена черта; двете светват в цвета на акцента при посочване и докато се влачи. Курсорът е ↕
// (или ↔ при хоризонтален плъзгач). Двоен клик върху дръжка праща handleDoubleClicked — в прозореца той
// връща обичайната височина на полето за въпроса. Иначе дръжката е прозрачна (фонът на прозореца се вижда).
class GripSplitter : public QSplitter
{
    Q_OBJECT

public:
    static constexpr int kHandleWidth = 12;  // дебелината на дръжката (мястото между частите), в пиксели

    explicit GripSplitter(Qt::Orientation orientation, QWidget *parent = nullptr);

    // Подсказката на дръжките — и на тези, които ще се създадат по-късно.
    void setHandleToolTip(const QString &text);
    QString handleToolTip() const { return m_handleToolTip; }

signals:
    // Двоен клик с левия бутон върху дръжката с номер index (както в handle(index): пред widget(index)).
    void handleDoubleClicked(int index);

protected:
    QSplitterHandle *createHandle() override;

private:
    QString m_handleToolTip;
};

// Дръжката на GripSplitter. Активна е при посочване и докато е натисната.
class GripSplitterHandle : public QSplitterHandle
{
    Q_OBJECT

public:
    static constexpr int kGripLength = 44;    // чертата: дължина и дебелина, в пиксели
    static constexpr int kGripThickness = 4;

    GripSplitterHandle(Qt::Orientation orientation, QSplitter *parent);

    bool isActive() const { return m_hover || m_pressed; }
    static QColor idleColor();    // сиво-синкаво, полупрозрачно — вижда се и в светла, и в тъмна тема
    static QColor activeColor();  // акцентът на бутоните с портрети

protected:
    void paintEvent(QPaintEvent *event) override;
    void enterEvent(QEnterEvent *event) override;
    void leaveEvent(QEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;
    void mouseReleaseEvent(QMouseEvent *event) override;
    void mouseDoubleClickEvent(QMouseEvent *event) override;

private:
    bool m_hover = false;
    bool m_pressed = false;
};
