#pragma once
#include <QThreadPool>
#include <QTimer>
#include <QWidget>
#include <atomic>
#include <memory>

#include "annot/object_scan.h"
#include "ui/canvas.h"
#include "ui/editor.h"

class QComboBox;
class QLabel;
class QLineEdit;
class QPushButton;
class QTableView;

namespace cs {

/// The objects of a layer in a table, filtered and sorted, to go through them one by
/// one. What is chosen in the table is selected on the slide. The table is read in the
/// background, and only while this is visible.
class ObjectList : public QWidget {
    Q_OBJECT
public:
    ObjectList(AnnotationPanel* panel, Editor* editor, Canvas* canvas);
    ~ObjectList() override;

    /// Goes to the next (1) or previous (-1) object of the table.
    void step(int by);
    bool busy() const { return reading_ != nullptr; }
    int count() const;
    /// Moves the slide so that a selected object is in the middle and well visible.
    void show(const Editor::Selected& object);

signals:
    void message(const QString& text, bool error);

protected:
    void showEvent(QShowEvent*) override;

private:
    class Model;
    /// What the table was read from; another state means it has to be read again.
    struct State {
        int layer = -1;
        int64_t id = -1, revision = -1;
        std::vector<int64_t> groups;
        bool operator==(const State&) const = default;
    };
    State state() const;
    void relist();
    void follow();
    void read();
    void filled(std::shared_ptr<const std::vector<ObjectRow>> rows);
    void chosen();
    void describe();

    AnnotationPanel* panel_;
    Editor* editor_;
    Canvas* canvas_;
    QComboBox *layer_, *group_, *attribute_, *test_;
    QLineEdit* value_;
    QLabel* count_;
    QPushButton* refresh_;
    QTableView* table_;
    Model* model_;
    State read_;
    QTimer soon_;
    double lastMs_ = 0;
    std::shared_ptr<std::atomic<bool>> reading_;  // to cancel it
    int row_ = -1;          // where the review is
    int64_t object_ = -1;   // the object there; -1: it is gone, and the next one has its row
    bool quiet_ = false;
    QThreadPool worker_;
};

}  // namespace cs
