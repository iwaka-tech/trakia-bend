#include "QueryEdit.h"

#include <QKeyEvent>

QueryEdit::QueryEdit(QWidget *parent)
    : QPlainTextEdit(parent)
{
}

void QueryEdit::keyPressEvent(QKeyEvent *event)
{
    const bool enter = event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter;
    if (!enter || isReadOnly()) {
        QPlainTextEdit::keyPressEvent(event);
        return;
    }
    // Enter от цифровата клавиатура е същият като големия.
    const Qt::KeyboardModifiers keypad = event->modifiers() & Qt::KeypadModifier;
    const Qt::KeyboardModifiers modifiers = event->modifiers() & ~Qt::KeypadModifier;
    if (modifiers == Qt::NoModifier || modifiers == Qt::ControlModifier) {
        event->accept();
        if (!event->isAutoRepeat())
            emit sendRequested();
    } else if (modifiers == Qt::ShiftModifier) {
        // Нов абзац, както при досегашния Enter, а не „мекият“ ред (U+2028), който QPlainTextEdit слага
        // за Shift+Enter.
        QKeyEvent newLine(QEvent::KeyPress, event->key(), keypad, event->text(), event->isAutoRepeat(),
                          event->count());
        QPlainTextEdit::keyPressEvent(&newLine);
        event->setAccepted(newLine.isAccepted());
    } else {
        QPlainTextEdit::keyPressEvent(event);
    }
}
