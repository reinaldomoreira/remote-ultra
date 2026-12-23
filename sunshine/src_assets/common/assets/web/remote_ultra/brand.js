import { homepage, name } from '../../../../../../packaging/brand.json'

export { homepage, name }

/**
 * @brief Put the product's name in place of upstream's in every text.
 *
 * @param {string|object} messages Text, or texts nested under their keys.
 * @return {string|object} The same shape with our name.
 */
export function rebrand(messages) {
    if (typeof messages === 'string') {
        return messages.replaceAll('Sunshine', name)
    }
    return Object.fromEntries(Object.entries(messages).map(([key, message]) => [key, rebrand(message)]))
}
