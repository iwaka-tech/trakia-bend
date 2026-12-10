#pragma once

#include <QImage>
#include <QPixmap>
#include <QString>
#include <QWidget>

class QMovie;

// Централният widget на прозореца с фон по избор: PNG, JPEG или анимиран GIF. Картинката е „cover“ —
// запълва прозореца, центрирана, без разтягане. Отгоре стои полупрозрачен слой в цвета на прозореца,
// за да се чете текстът. GIF-ът се анимира с QMovie: всеки кадър се мащабира веднъж (при смяна на
// кадъра или на размера), а анимацията спира, докато прозорецът е минимизиран или скрит.
// Без картинка widget-ът е прозрачен — вижда се обичайният фон на прозореца.
class BackgroundWidget : public QWidget
{
    Q_OBJECT

public:
    // Колко е приглушена картинката (непрозрачност на слоя отгоре).
    enum class Dim { Light, Medium, Strong };

    explicit BackgroundWidget(QWidget *parent = nullptr);
    ~BackgroundWidget() override;

    // Зарежда файла. При липсващ, непознат или повреден файл връща false (с причината в *error), а
    // фонът остава празен. Много големите картинки се смаляват при зареждане (до kMaxSide по дългата страна).
    bool setImageFile(const QString &path, QString *error = nullptr);
    void clearImage();
    bool hasImage() const;
    QString imagePath() const { return m_path; }
    bool isAnimated() const { return m_movie != nullptr; }
    bool isPlaying() const;
    int frameCount() const;    // -1, ако не е известен; 1 за статична картинка
    int currentFrame() const;  // номерът на показания кадър (за GIF)

    void setDim(Dim dim);
    Dim dim() const { return m_dim; }
    static double dimOpacity(Dim dim);  // непрозрачността на слоя: слабо < средно < силно
    static QString dimKey(Dim dim);     // "light" | "medium" | "strong" (за QSettings)
    static Dim dimFromKey(const QString &key, Dim fallback = Dim::Medium);

    // Мащабираният кадър, който се рисува (за тестове и снимки).
    QPixmap scaledFrame() const { return m_scaled; }

    static constexpr int kMaxSide = 3840;

signals:
    void frameChanged(int frame);

protected:
    void paintEvent(QPaintEvent *event) override;
    void resizeEvent(QResizeEvent *event) override;
    void showEvent(QShowEvent *event) override;
    void hideEvent(QHideEvent *event) override;
    bool eventFilter(QObject *watched, QEvent *event) override;

private:
    void rescale();          // текущата картинка (или кадър) → m_scaled за размера на widget-а
    void updatePlayback();   // пуска или спира GIF-а според видимостта на прозореца
    void watchWindow();      // следи минимизирането на прозореца

    QString m_path;
    QImage m_image;           // статичната картинка
    QMovie *m_movie = nullptr;
    QPixmap m_scaled;
    Dim m_dim = Dim::Medium;
    QWidget *m_watchedWindow = nullptr;
};
