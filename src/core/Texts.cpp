#include "core/Texts.hpp"

namespace livereroll {
namespace {
struct Text {
    std::string_view language, enchantments, trades;
};
constexpr Text kTexts[] = {
    {"en", "Reroll Enchantments", "Reroll Trades"},
    {"ar", "تغيير التعويذات", "تغيير العروض"},
    {"de", "Verzauberungen neu auswürfeln", "Angebote neu auswürfeln"},
    {"es", "Cambiar encantamientos", "Cambiar intercambios"},
    {"fr", "Relancer les enchantements", "Relancer les échanges"},
    {"id", "Acak ulang pesona", "Acak ulang perdagangan"},
    {"in", "Acak ulang pesona", "Acak ulang perdagangan"}, // Android's older code for Indonesian
    {"it", "Rigenera incantesimi", "Rigenera scambi"},
    {"ja", "エンチャントを引き直す", "取引を引き直す"},
    {"ko", "마법 부여 다시 뽑기", "거래 다시 뽑기"},
    {"ms", "Rawak semula sihir", "Rawak semula dagangan"},
    {"nl", "Betoveringen opnieuw rollen", "Ruilaanbod opnieuw rollen"},
    {"pl", "Wylosuj zaklęcia ponownie", "Wylosuj oferty ponownie"},
    {"pt", "Sortear encantamentos de novo", "Sortear trocas de novo"},
    {"ru", "Обновить чары", "Обновить сделки"},
    {"tr", "Büyüleri yenile", "Takasları yenile"},
    {"uk", "Оновити чари", "Оновити угоди"},
    {"vi", "Đổi phù phép", "Đổi giao dịch"},
    {"zh-TW", "重新抽取附魔", "重新抽取交易"},
    {"zh", "重新随机附魔", "重新随机交易"},
};
} // namespace

std::string_view tooltipText(Screen screen, std::string_view language) {
    const Text* best = &kTexts[0];
    for (const auto& t : kTexts) {
        if (language == t.language) {
            best = &t;
            break;
        }
        if (language.size() > t.language.size() && language.starts_with(t.language) &&
            language[t.language.size()] == '-' && best == &kTexts[0])
            best = &t;
    }
    return screen == Screen::Enchanting ? best->enchantments : best->trades;
}

} // namespace livereroll
