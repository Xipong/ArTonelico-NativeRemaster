# Русская локализация

- [Исходники кампании](ru-campaign/README.md): `story.targets.json` и `ui.targets.json` — канонические авторские цели. Их можно править и компилировать с собственным японским retail без приватной XLSX.
- [Редактируемые диалоги](EDITABLE_DIALOGUE.md), [пролог](RU_OPENING.md), [книга переводчика](WORKBOOK.md) — отдельные форматы и рабочие процессы. Не создавайте второй набор целей для уже существующей записи.
- [Нативные подписи](../docs/localization/native-texture-labels.md), [боевые подписи](../docs/localization/native-battle-captions.md), [рисованные текстуры](texture-localization.md).

Источник смысла и идентичности — японский retail `SLPS-25604`, не английский prototype с тем же именем ELF. [Владельцы и границы перевода](../docs/localization-workflow/ar-tonelico.md).

Кампания собирается через `tools/compile_campaign_targets.py`; для отдельного старого комплекта пролога и XLSX см. [сборку пакетов из SOURCE](../docs/localization/native-russian-adapter.md#сборка-пакетов-из-source). PLAYER по умолчанию японский. Установка и выбор перевода описаны в [руководстве игрока](../docs/player/README.md).
