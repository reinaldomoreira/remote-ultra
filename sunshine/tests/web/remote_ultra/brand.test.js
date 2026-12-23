import { describe, expect, it } from 'vitest'
import en from '../../../src_assets/common/assets/web/public/assets/locale/en.json'
import { loadLocaleMessages } from '../../../src_assets/common/assets/web/locale.js'
import { name } from '../../../src_assets/common/assets/web/remote_ultra/brand.js'

describe('product name', () => {
  it('replaces the name of upstream in the English texts', async () => {
    const { messages } = await loadLocaleMessages('en')

    expect(JSON.stringify(en)).toContain('Sunshine')
    expect(JSON.stringify(messages)).not.toContain('Sunshine')
    expect(messages.en.index.welcome).toBe(en.index.welcome.replace('Sunshine', name))
  })

  it('replaces it in a translation, inflected or not, and leaves the rest alone', async () => {
    const { messages } = await loadLocaleMessages('de', async () => ({ a: { b: 'Sunshines {count} für Moonlight', sunshine: 'sunshine.conf' } }))

    expect(messages.de).toEqual({ a: { b: `${name}s {count} für Moonlight`, sunshine: 'sunshine.conf' } })
  })
})
