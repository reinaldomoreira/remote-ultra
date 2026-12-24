import portuguese from './pt_BR.json'

/**
 * @brief Put our own texts over a translation of upstream.
 *
 * Only Brazilian Portuguese has them. Any other language loses upstream's translation of the texts we reworded,
 * which says something else now, so that Vue I18n shows our English.
 *
 * @param {object} messages Upstream's translation.
 * @param {string} locale Its locale identifier.
 * @param {object} [own] Our texts, nested like the translation.
 * @return {object} The translation with our texts.
 */
export function withOwnTexts(messages, locale, own = portuguese) {
    const result = { ...messages }
    for (const [key, text] of Object.entries(own)) {
        if (typeof text === 'object') {
            if (key in result || locale === 'pt_BR') {
                result[key] = withOwnTexts(result[key] ?? {}, locale, text)
            }
        } else if (locale === 'pt_BR') {
            result[key] = text
        } else {
            delete result[key]
        }
    }
    return result
}
