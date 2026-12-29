#include "ui/display_panel.h"

#include <QAction>
#include <QCheckBox>
#include <QGridLayout>
#include <QLabel>
#include <QSlider>

namespace cs {

DisplayPanel::DisplayPanel(QWidget* parent)
    : QWidget(parent), image_(new QSlider(Qt::Horizontal)), masks_(new QSlider(Qt::Horizontal)), annotations_(new QSlider(Qt::Horizontal)), fill_(new QAction(tr("&Fill polygons"), this)) {
    auto* grid = new QGridLayout(this);
    int row = 0;
    const auto add = [&](QSlider* slider, const char* name, const QString& text, const QString& tip, int now) {
        slider->setObjectName(name);
        slider->setRange(0, 100);
        slider->setPageStep(10);
        slider->setValue(now);
        slider->setToolTip(tip);
        auto* label = new QLabel(text);
        label->setBuddy(slider);
        auto* value = new QLabel;
        value->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
        value->setMinimumWidth(value->fontMetrics().horizontalAdvance(tr("%1 %").arg(100)));
        const auto show = [value](int v) { value->setText(tr("%1 %").arg(v)); };
        show(now);
        connect(slider, &QSlider::valueChanged, this, [this, show](int v) {
            show(v);
            emit changed(sceneStyle());
        });
        grid->addWidget(label, row, 0), grid->addWidget(slider, row, 1), grid->addWidget(value, row++, 2);
    };
    add(image_, "imageOpacity", tr("&Image"), tr("Fades the image to white"), 100);
    add(masks_, "maskOpacity", tr("&Masks"), tr("Fades the masks"), 50);
    add(annotations_, "annotationOpacity", tr("&Annotations"), tr("Fades the annotations"), 100);

    fill_->setCheckable(true);
    fill_->setChecked(true);
    fill_->setShortcut(QKeySequence("O"));
    auto* box = new QCheckBox(tr("&Fill polygons"));
    box->setToolTip(tr("Off: outlines only (O)"));
    box->setChecked(true);
    connect(box, &QCheckBox::toggled, fill_, &QAction::setChecked);
    connect(fill_, &QAction::toggled, box, &QCheckBox::setChecked);
    connect(fill_, &QAction::toggled, this, [this] { emit changed(sceneStyle()); });
    grid->addWidget(box, row, 0, 1, 3);
    setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);
}

SceneStyle DisplayPanel::sceneStyle() const {
    SceneStyle s;
    s.imageOpacity = float(image_->value()) / 100;
    s.maskOpacity = float(masks_->value()) / 100;
    s.annotationOpacity = float(annotations_->value()) / 100;
    s.fill = fill_->isChecked();
    return s;
}

}  // namespace cs
