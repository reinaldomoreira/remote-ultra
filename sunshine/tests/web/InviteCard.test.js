import { mount, flushPromises } from '@vue/test-utils'
import { afterEach, beforeEach, describe, expect, it, vi } from 'vitest'

import Pin from '../../src_assets/common/assets/web/Pin.vue'
import InviteCard from '../../src_assets/common/assets/web/remote_ultra/InviteCard.vue'
import en from '../../src_assets/common/assets/web/public/assets/locale/en.json'
import portuguese from '../../src_assets/common/assets/web/remote_ultra/pt_BR.json'

vi.mock('../../src_assets/common/assets/web/Navbar.vue', () => ({ default: { template: '<nav></nav>' } }))

const texts = en.remote_ultra
const translate = key => key.split('.').reduce((node, part) => node?.[part], en) ?? `missing: ${key}`
const link = `https://example.com/invite/#A${'b'.repeat(43)}`
const none = { status: true, available: true }
const live = { ...none, link, expires_in: 23 * 3600 + 5 * 60 + 59, connected: true }
const invited = (id, more = {}) => ({ id, name: 'Phone of Ana', address: '', invitation: true, paired_as: null, ...more })

let invite
let network
let pairings
let refusal
let wrapper

const answer = (body, status = 200) => ({ ok: status === 200, status, json: async () => body, clone: () => answer(body, status) })
const calls = (method, url) => fetch.mock.calls.filter(([address, options]) => options?.method === method && address === url)

async function show(component = InviteCard) {
  wrapper = mount(component, {
    attachTo: document.body,
    global: { mocks: { $t: translate }, provide: { i18n: { t: translate } } },
  })
  await flushPromises()
}

async function press(id) {
  await wrapper.get(id).trigger('click')
  await flushPromises()
}

beforeEach(() => {
  vi.useFakeTimers()
  vi.spyOn(console, 'error').mockImplementation(() => {})
  invite = none
  network = { v4: 'mapped', external_ip: '203.0.113.7', v6: 'none', double_nat: false, conflicts: ['TCP 47989'] }
  pairings = []
  refusal = null
  vi.stubGlobal('fetch', vi.fn(async (url, options) => {
    if (options.method !== 'GET') {
      return refusal ? answer({ status: false, error: refusal }, 400) : answer({ status: true })
    }
    return answer({
      './api/invite': invite,
      './api/remote-ultra/network': network,
      './api/pin': { pairings },
      './api/config': { platform: 'windows' },
    }[url])
  }))
})

afterEach(() => {
  wrapper.unmount()
  vi.useRealTimers()
  vi.unstubAllGlobals()
  vi.restoreAllMocks()
})

describe('InviteCard', () => {
  it('stays hidden and quiet while there are no invitations', async () => {
    invite = { status: true, available: false }
    await show()
    await vi.advanceTimersByTimeAsync(60000)
    expect(wrapper.find('.card').exists()).toBe(false)
    expect(fetch).toHaveBeenCalledTimes(1)
  })

  it('makes a link and shows it with the time left', async () => {
    await show()
    expect(wrapper.find('#invite-link').exists()).toBe(false)
    invite = live
    await press('#invite-make')
    expect(calls('POST', './api/invite')).toHaveLength(1)
    expect(wrapper.get('#invite-link').element.value).toBe(link)
    expect(wrapper.get('#invite-left').text()).toContain('23 h 5 min')
    expect(wrapper.find('#invite-make').exists()).toBe(false)
  })

  it('cancels the link', async () => {
    invite = live
    await show()
    invite = none
    await press('#invite-cancel')
    expect(calls('DELETE', './api/invite')).toHaveLength(1)
    expect(wrapper.find('#invite-link').exists()).toBe(false)
  })

  it('copies the link', async () => {
    vi.stubGlobal('navigator', { clipboard: { writeText: vi.fn() } })
    invite = live
    await show()
    await press('#invite-copy')
    expect(navigator.clipboard.writeText).toHaveBeenCalledWith(link)
    expect(wrapper.text()).toContain(texts.invite_copied)
  })

  it('selects the link where the browser does not copy', async () => {
    vi.stubGlobal('navigator', {})
    invite = live
    await show()
    await press('#invite-copy')
    const field = wrapper.get('#invite-link').element
    expect(field.selectionEnd - field.selectionStart).toBe(link.length)
    expect(wrapper.text()).toContain(texts.invite_copy_failed)
  })

  it('says that connections from the internet are off', async () => {
    network = { v4: 'off', v6: 'none', double_nat: false, conflicts: [] }
    await show()
    expect(wrapper.get('#invite-network').text()).toBe(texts.invite_off)
  })

  it('shows what the router reported', async () => {
    await show()
    expect(wrapper.get('#invite-network').text()).toContain(texts.network_v4_mapped)
    expect(wrapper.get('#invite-network').text()).toContain('203.0.113.7')
    expect(wrapper.get('#invite-network').text()).toContain('TCP 47989')
    expect(wrapper.text()).not.toContain('missing:')
  })

  it.each([['exists', 'account_error_changed'], ['certificate', 'invite_error_certificate'], ['failed', 'account_error_failed']])('explains the refusal %s', async (error, text) => {
    await show()
    refusal = error
    await press('#invite-make')
    expect(wrapper.get('[role=alert]').text()).toBe(texts[text])
  })

  it('always says where an approval that is not here comes from', async () => {
    await show()
    expect(wrapper.get('#invite-elsewhere').text()).toBe(texts.invite_elsewhere)
    invite = live
    await vi.advanceTimersByTimeAsync(5000)
    expect(wrapper.get('#invite-elsewhere').text()).toBe(texts.invite_elsewhere)
  })

  it('has every text in Portuguese', () => {
    for (const key of Object.keys(texts).filter(name => name.startsWith('invite'))) {
      expect(portuguese.remote_ultra[key], key).toBeTruthy()
    }
  })
})

describe('A request through a link on the pairing page', () => {
  it('has no address, an unverified name and only the choices of a guest', async () => {
    pairings = [invited('a')]
    await show(Pin)
    expect(wrapper.get('option[value=a]').text()).toBe(`Phone of Ana — ${texts.invite_request}`)
    expect(wrapper.find('#access-own').exists()).toBe(false)
    expect(wrapper.find('#invite-paired-as').exists()).toBe(false)
    await wrapper.get('#pin-input').setValue('1234')
    await wrapper.get('#name-input').setValue('Ana')
    await wrapper.get('#form').trigger('submit')
    await flushPromises()
    expect(JSON.parse(calls('POST', './api/pin')[0][1].body)).toMatchObject({ pairing_id: 'a', access: 'view', expires_in: 7200 })
  })

  it('starts each request with the least access', async () => {
    pairings = [invited('a'), invited('b')]
    await show(Pin)
    await wrapper.get('#pairing-input').setValue('a')
    await wrapper.get('#access-level').setValue('full')
    await wrapper.get('#pairing-input').setValue('b')
    expect(wrapper.get('#access-level').element.value).toBe('view')
    expect(wrapper.get('button[type=submit]').element.disabled).toBe(false)
  })

  it('asks whose device it is again for a request with a PIN', async () => {
    pairings = [invited('a'), { id: 'b', name: 'Laptop', address: '192.0.2.1', invitation: false }]
    await show(Pin)
    await wrapper.get('#pairing-input').setValue('a')
    await wrapper.get('#pairing-input').setValue('b')
    expect(wrapper.find('#access-own').exists()).toBe(true)
    expect(wrapper.get('button[type=submit]').element.disabled).toBe(true)
  })

  it('names the paired device that the approval replaces', async () => {
    pairings = [invited('a', { paired_as: 'Laptop of Ana' })]
    await show(Pin)
    expect(wrapper.get('#invite-paired-as').text()).toContain('Laptop of Ana')
  })

  it('announces a paired device that has no name', async () => {
    pairings = [invited('a', { paired_as: '' })]
    await show(Pin)
    expect(wrapper.get('#invite-paired-as').text()).toContain(en.pin.unknown_device)
  })

  it('says after a wrong number what to tell the friend', async () => {
    pairings = [invited('a')]
    await show(Pin)
    refusal = 'wrong'
    await wrapper.get('#form').trigger('submit')
    await flushPromises()
    expect(wrapper.text()).toContain(texts.invite_refused)
  })
})
