#pragma once

#include <QPlainTextEdit>

class QKeyEvent;

// Полето за въпроса — като в чат:
//  - Enter изпраща (сигнал sendRequested); също Enter от цифровата клавиатура и Ctrl+Enter (досегашният
//    начин);
//  - Shift+Enter прави нов ред — нов абзац, както досегашният Enter.
// Задържан Enter (автоматично повторение) не праща отново. Поле само за четене (докато тече заявка) не
// праща и не пише. Обикновеният QShortcut не става за Enter: текстовото поле го взема за себе си, преди
// да стигне до бързите клавиши.
class QueryEdit : public QPlainTextEdit
{
    Q_OBJECT

public:
    explicit QueryEdit(QWidget *parent = nullptr);

signals:
    void sendRequested();

protected:
    void keyPressEvent(QKeyEvent *event) override;
};
