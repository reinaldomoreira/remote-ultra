import { describe, expect, it } from 'vitest'
import en from '../../../src_assets/common/assets/web/public/assets/locale/en.json'
import upstreamPortuguese from '../../../src_assets/common/assets/web/public/assets/locale/pt_BR.json'
import ownPortuguese from '../../../src_assets/common/assets/web/remote_ultra/pt_BR.json'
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

describe('our own texts', () => {
  // Texts of upstream that it has not translated yet. After a sync, add its new ones here.
  const untranslatedByUpstream = [
    'config.audio_sink_manual',
    'config.audio_sink_not_detected',
    'config.dscp_tagging',
    'config.dscp_tagging_desc',
    'config.h263p_mode',
    'config.h263p_mode_0',
    'config.h263p_mode_1',
    'config.h263p_mode_2',
    'config.h263p_mode_desc',
    'config.kms_vblank_capture',
    'config.kms_vblank_capture_desc',
    'config.max_stream_resolution',
    'config.max_stream_resolution_desc',
    'config.mpeg2_mode',
    'config.mpeg2_mode_0',
    'config.mpeg2_mode_1',
    'config.mpeg2_mode_2',
    'config.mpeg2_mode_desc',
    'config.output_name_adapter',
    'config.output_name_manual',
    'config.output_name_suggestions',
    'config.update_check_command',
    'config.update_check_command_desc',
    'config.update_check_interval',
    'config.update_check_interval_desc',
    'config.update_command',
    'config.update_command_desc',
    'config.update_command_enabled',
    'config.update_command_enabled_desc',
    'config.update_command_portable_warning',
    'config.update_source',
    'config.update_source_custom',
    'config.update_source_desc',
    'config.web_ui_base_path',
    'config.web_ui_base_path_desc',
  ]
  const keys = (messages, prefix = '') => Object.entries(messages).flatMap(([key, text]) =>
    typeof text === 'string' ? [prefix + key] : keys(text, `${prefix}${key}.`))

  it('all have a Portuguese entry', () => {
    const known = new Set([...keys(upstreamPortuguese), ...keys(ownPortuguese), ...untranslatedByUpstream])

    expect(keys(en).filter(key => !known.has(key))).toEqual([])
  })

  it('have no Portuguese entry without an English one', () => {
    const english = new Set(keys(en))

    expect(keys(ownPortuguese).filter(key => !english.has(key))).toEqual([])
  })

  it('replace the Portuguese of upstream', async () => {
    const { messages } = await loadLocaleMessages('pt_BR', async () => structuredClone(upstreamPortuguese))

    expect(messages.pt_BR.config.upnp).toBe(ownPortuguese.config.upnp)
    expect(messages.pt_BR.remote_ultra).toEqual(ownPortuguese.remote_ultra)
    expect(messages.pt_BR.config.port).toBe(upstreamPortuguese.config.port)
  })

  it('tell where the first password comes from in English where there is no translation', async () => {
    const { messages } = await loadLocaleMessages('de', async () => ({ remote_ultra: {}, welcome: { create_creds: 'Erstelle einen Benutzer' } }))

    expect(messages.de.remote_ultra?.first_password).toBeUndefined()
    expect(messages.en.remote_ultra.first_password).toContain('This computer')
  })

  it('stay English in other languages, also where upstream translates the text we reworded', async () => {
    const { messages } = await loadLocaleMessages('de', async () => ({ config: { upnp: 'UPnP', port: 'Port' } }))

    expect(messages.de).toEqual({ config: { port: 'Port' } })
  })
})
