# Документация Driscord Client

Архитектурная документация и API-контракт клиента Driscord.

## Архитектура и медиа-стек

- [Архитектура клиента](architecture.md)
- [Кодирование и декодирование стрима](stream-encode-decode.md)
- [Голосовой битрейт и Opus](voice-bitrate-opus.md)
- [Лёгкий веб-клиент](web-client.md)
- [Экраны веб-клиента и соответствие QML](web-qml-screens.md)

## API-контракт и схемы

- `docs/api/` и `docs/definitions/`: OpenAPI/YAML-схемы REST/Gateway и клиентских типов (кодогенерация через `scripts/gen_api.py`).
- `docs/ui-contract.json`: контракт токенов темы и базовой геометрии для проверки `scripts/check_ui_contract.py`.
