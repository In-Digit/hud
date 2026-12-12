#!/usr/bin/env bash
# Применить локальные патчи к managed_components.
#
# ЗАЧЕМ: managed_components/ не в git — его пересоздаёт component manager
# при каждом обновлении зависимостей. Наши правки там теряются.
# Патчи лежат в patches/ и переживают обновление.
#
# ЗАПУСКАТЬ после: idf.py update-dependencies или смены версии в idf_component.yml
set -u
cd "$(dirname "${BASH_SOURCE[0]}")/.."

for p in patches/*.patch; do
    [ -e "$p" ] || continue
    echo "=== $p"
    if patch -p0 -R -N --dry-run --silent < "$p" >/dev/null 2>&1; then
        echo "    уже применён — пропуск"
    elif patch -p0 -N --dry-run --silent < "$p" >/dev/null 2>&1; then
        patch -p0 -N < "$p" >/dev/null
        echo "    применён"
    else
        echo "    !!! не применяется: конфликт, проверь руками"
    fi
done
