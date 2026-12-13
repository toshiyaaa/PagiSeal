#pragma once

#include "core/stamp/StampTemplate.h"

#include <QWidget>

class QCheckBox;
class QComboBox;
class QDateTimeEdit;
class QListWidget;

namespace pagiseal::app {

class StampLibrary;

// 右側に出す、印鑑の一覧
class StampPanel : public QWidget {
    Q_OBJECT
public:
    explicit StampPanel(StampLibrary* library, QWidget* parent = nullptr);

    bool keepStamping() const;
    stamp::StampValues values(const QString& fileName, const QString& stampId) const;
    void choose(const QString& id);
    void createFromText();
    void createFromImage();
    void setProfile();
    void chooseSeam(); // 一覧で選んでいる印鑑を、割印として押す

signals:
    void stampChosen(const pagiseal::stamp::StampTemplate& stamp);
    void seamRequested(const pagiseal::stamp::StampTemplate& stamp); // 割印

private:
    void refresh();
    void edit(const stamp::StampTemplate& stamp);
    void showMenu(const QPoint& position);
    std::optional<stamp::StampTemplate> current() const;

    StampLibrary* m_library;
    QComboBox* m_filter;
    QListWidget* m_list;
    QCheckBox* m_fixedDate;
    QDateTimeEdit* m_date;
    QCheckBox* m_keep;
};

} // namespace pagiseal::app
