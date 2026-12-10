#pragma once

#include <QImage>
#include <QPointer>
#include <QPushButton>

class QLabel;
class QTimer;
class QVariantAnimation;

// Кръгъл бутон с портрет и значка — по дизайна „иконка с личност“: Джоузеф Вайценбаум на „Нов разговор“,
// Марин Дринов на „Покажи източниците“, Софроний Врачански на „Копирай“. Картинката е от ресурсите
// (:/icons/*.png — кръг и значка върху прозрачен фон). Текстът не се рисува: остава за достъпността, а
// подсказката казва какво прави бутонът. При посочване портретът леко нараства, натиснат се свива, забранен
// е сив и полупрозрачен, а включен превключвател (setCheckable) има пръстен в цвета на акцента.
class PortraitButton : public QPushButton
{
    Q_OBJECT

public:
    PortraitButton(const QString &text, const QString &imagePath, int size, QWidget *parent = nullptr);

    QSize sizeHint() const override;
    QSize minimumSizeHint() const override;
    bool hasPortrait() const { return !m_portrait.isNull(); }
    int portraitSize() const { return m_size; }

    // Кратко балонче над бутона (например „Копирано“); изчезва след msec милисекунди.
    void showBubble(const QString &text, int msec = 1500);

protected:
    void paintEvent(QPaintEvent *event) override;
    void enterEvent(QEnterEvent *event) override;
    void leaveEvent(QEvent *event) override;

private:
    void animateHover(qreal target);
    void updateCache(qreal devicePixelRatio);

    QImage m_portrait;      // оригиналът (256×256)
    QImage m_cache;         // смален до размера на бутона за текущия devicePixelRatio
    QImage m_cacheDisabled; // същият, в сиво
    int m_cachePixels = 0;
    int m_size;
    qreal m_hover = 0;  // 0 → 1 при посочване (анимирано)
    QVariantAnimation *m_hoverAnimation;
    QPointer<QLabel> m_bubble;  // дете на прозореца, за да се вижда над съседните елементи
    QTimer *m_bubbleTimer = nullptr;
};
