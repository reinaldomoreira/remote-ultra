import { mount, flushPromises } from '@vue/test-utils'
import { afterEach, beforeEach, describe, expect, it, vi } from 'vitest'

import AccountCard from '../../src_assets/common/assets/web/remote_ultra/AccountCard.vue'
import en from '../../src_assets/common/assets/web/public/assets/locale/en.json'
import portuguese from '../../src_assets/common/assets/web/remote_ultra/pt_BR.json'

const texts = en.remote_ultra
const translate = key => key.split('.').reduce((node, part) => node?.[part], en) ?? `missing: ${key}`
const outside = { status: true, available: true, joined: false, devices: [], connected: false, list_version: 0, problems: [] }
const joining = (state, more = {}) => ({ ...outside, join: { state, digits: '', reason: '', ...more } })
const inside = {
  ...outside,
  joined: true,
  connected: true,
  list_version: 3,
  devices: [
    { kind: 'client', name: '<img src=x onerror=alert(1)>', certificate_sha256: 'a', this: false },
    { kind: 'host', name: 'Office', certificate_sha256: 'b', this: true },
    { kind: 'fridge', name: '', certificate_sha256: '', this: false },
  ],
}

let host
let refusal
let hidden
let wrapper

const answer = (body, status = 200) => ({ ok: status === 200, status, json: async () => body, clone: () => answer(body, status) })
const posts = () => fetch.mock.calls.filter(([, options]) => options.method === 'POST')
const reads = () => fetch.mock.calls.length - posts().length
const button = text => wrapper.findAll('button').find(candidate => candidate.text() === text)

/**
 * @brief Show the card on a page whose host answers with `host`, and refuses changes with `refusal`.
 *
 * @param {object} account Answer of the host.
 */
async function show(account) {
  host = account
  wrapper = mount(AccountCard, { attachTo: document.body, global: { mocks: { $t: translate } } })
  await flushPromises()
}

/**
 * @brief Press a button.
 *
 * @param {string} text Its text.
 */
async function press(text) {
  button(text).element.focus()
  await button(text).trigger('click')
  await flushPromises()
}

/**
 * @brief Hide or show the page.
 *
 * @param {boolean} value Whether it is hidden.
 */
async function setHidden(value) {
  hidden = value
  document.dispatchEvent(new Event('visibilitychange'))
  await flushPromises()
}

beforeEach(() => {
  vi.useFakeTimers()
  vi.spyOn(console, 'error').mockImplementation(() => {})
  refusal = null
  hidden = false
  vi.spyOn(document, 'hidden', 'get').mockImplementation(() => hidden)
  vi.stubGlobal('fetch', vi.fn(async (_url, options) => {
    if (options.method === 'POST') {
      return refusal ? answer({ status: false, error: refusal }, 400) : answer({ status: true })
    }
    return answer(host)
  }))
})

afterEach(() => {
  wrapper.unmount()
  vi.useRealTimers()
  vi.unstubAllGlobals()
  vi.restoreAllMocks()
})

describe('account that is not available', () => {
  it('shows nothing and asks only once', async () => {
    await show({ status: true, available: false })
    await vi.advanceTimersByTimeAsync(60000)
    await setHidden(false)
    expect(wrapper.text()).toBe('')
    expect(fetch).toHaveBeenCalledTimes(1)
  })

  it('shows nothing when the first answer fails', async () => {
    fetch.mockResolvedValue(answer({}, 500))
    await show(null)
    await vi.advanceTimersByTimeAsync(60000)
    expect(wrapper.text()).toBe('')
    expect(fetch).toHaveBeenCalledTimes(1)
  })
})

describe('joining an account', () => {
  it('sends the code and moves to the new state', async () => {
    await show(outside)
    expect(wrapper.text()).toContain(texts.account_idle)
    await wrapper.get('#account-code').setValue('7kqm')
    host = joining('looking')
    wrapper.get('[type="submit"]').element.focus()
    await wrapper.get('form').trigger('submit')
    await flushPromises()
    expect(posts()[0][0]).toBe('./api/account/join')
    expect(posts()[0][1].headers).toEqual({ 'Content-Type': 'application/json' })
    expect(JSON.parse(posts()[0][1].body)).toEqual({ code: '7kqm' })
    expect(document.activeElement.textContent).toBe(texts.account_looking)
  })

  it.each([
    ['bad_code', 'bad_code'],
    ['certificate', 'certificate'],
    ['joined', 'changed'],
    ['joining', 'changed'],
    ['unavailable', 'changed'],
    ['malformed', 'failed'],
    ['failed', 'failed'],
  ])('says why the host refused with "%s"', async (code, text) => {
    refusal = code
    await show(outside)
    await wrapper.get('#account-code').setValue('7kqm')
    await wrapper.get('form').trigger('submit')
    await flushPromises()
    expect(wrapper.get('[role="alert"]').text()).toBe(texts[`account_error_${text}`])
    expect(wrapper.get('#account-code').element.value).toBe('7kqm')
  })

  it.each([
    ['looking', 'cancel'],
    ['compare', 'account_not_same'],
    ['waiting', 'cancel'],
  ])('can be cancelled while "%s"', async (state, text) => {
    await show(joining(state, { digits: '012345' }))
    expect(wrapper.text()).toContain(texts[`account_${state}`])
    host = outside
    await press(texts[text] ?? en._common[text])
    expect(posts().map(([url]) => url)).toEqual(['./api/account/join/cancel'])
    expect(document.activeElement.id).toBe('account-code')
  })

  it('shows the digits and confirms them', async () => {
    await show(joining('compare', { digits: '012345' }))
    expect(wrapper.get('#account-digits [aria-hidden]').text()).toBe('012 345')
    host = joining('waiting', { digits: '012345' })
    await press(texts.account_same)
    expect(posts().map(([url]) => url)).toEqual(['./api/account/join/confirm'])
    expect(document.activeElement.textContent).toBe(texts.account_waiting)
  })

  it('says that there is nothing to confirm any more', async () => {
    await show(joining('compare', { digits: '012345' }))
    refusal = 'not_joining'
    host = outside
    await press(texts.account_same)
    expect(wrapper.get('[role="alert"]').text()).toBe(texts.account_error_changed)
    expect(wrapper.find('form').exists()).toBe(true)
  })

  it.each(['expired', 'ended', 'nobody', 'unreachable', 'not_saved', 'other'])('explains the end "%s"', async reason => {
    await show(joining('failed', { reason }))
    expect(wrapper.text()).toContain(texts[`account_failed_${reason}`])
    host = outside
    await press(texts.account_retry)
    expect(posts().map(([url]) => url)).toEqual(['./api/account/join/cancel'])
    expect(document.activeElement.id).toBe('account-code')
  })

  it('tells the page when the computer is in the account', async () => {
    await show(joining('waiting'))
    expect(wrapper.emitted('changed')).toBeUndefined()
    host = inside
    await vi.advanceTimersByTimeAsync(1000)
    expect(wrapper.text()).toContain(texts.account_joined)
    expect(wrapper.emitted('changed')).toHaveLength(1)
  })

  it('leaves the focus where the person is typing', async () => {
    const other = document.body.appendChild(document.createElement('input'))
    await show(joining('looking'))
    other.focus()
    host = joining('compare', { digits: '012345' })
    await vi.advanceTimersByTimeAsync(1000)
    expect(wrapper.text()).toContain(texts.account_compare)
    expect(document.activeElement).toBe(other)
    other.remove()
  })
})

describe('computer in an account', () => {
  it('lists the devices without reading their names as HTML', async () => {
    await show(inside)
    const [client, own, other] = wrapper.findAll('li')
    expect(client.text()).toContain('<img src=x onerror=alert(1)>')
    expect(client.text()).toContain(texts.account_kind_client)
    expect(wrapper.find('img').exists()).toBe(false)
    expect(own.text()).toContain(texts.account_this)
    expect(own.text()).toContain(texts.account_kind_host)
    expect(client.text()).not.toContain(texts.account_this)
    expect(other.text()).toContain(texts.account_no_name)
    expect(other.text()).toContain(texts.account_kind_other)
  })

  it.each([[true, 'connected'], [false, 'disconnected']])('says whether it is connected: %s', async (connected, text) => {
    await show({ ...inside, connected })
    expect(wrapper.get('#account-connection').text()).toBe(texts[`account_${text}`])
  })

  it.each(['unsaved', 'recovery', 'certificate'])('explains the problem "%s"', async problem => {
    await show({ ...inside, problems: [problem] })
    expect(wrapper.text()).toContain(texts[`account_problem_${problem}`])
  })

  it('leaves only after the confirmation', async () => {
    await show(inside)
    await press(texts.account_leave_button)
    expect(posts()).toHaveLength(0)
    expect(document.activeElement.textContent).toBe(texts.account_leave)
    host = outside
    await press(texts.account_leave_button)
    expect(posts().map(([url]) => url)).toEqual(['./api/account/leave'])
    expect(wrapper.find('form').exists()).toBe(true)
    expect(wrapper.emitted('changed')).toBeTruthy()
  })

  it('stays when the person cancels', async () => {
    await show(inside)
    await press(texts.account_leave_button)
    await press(en._common.cancel)
    expect(posts()).toHaveLength(0)
    expect(wrapper.find('li').exists()).toBe(true)
    expect(document.activeElement.textContent).toBe(texts.account_joined)
  })

  it.each([['not_saved', 'not_saved'], ['not_joined', 'changed']])('says why it could not leave: "%s"', async (code, text) => {
    refusal = code
    await show(inside)
    await press(texts.account_leave_button)
    await press(texts.account_leave_button)
    expect(wrapper.get('[role="alert"]').text()).toBe(texts[`account_error_${text}`])
    expect(wrapper.emitted('changed')).toHaveLength(1)
  })

  it('asks again after the account removed the computer meanwhile', async () => {
    await show(inside)
    await press(texts.account_leave_button)
    host = outside
    await vi.advanceTimersByTimeAsync(5000)
    host = inside
    await vi.advanceTimersByTimeAsync(5000)
    expect(wrapper.text()).toContain(texts.account_joined)
  })

  it('can leave an account that can\'t be read', async () => {
    await show({ ...outside, problems: ['unreadable'] })
    expect(wrapper.text()).toContain(texts.account_unreadable)
    await press(texts.account_leave_button)
    host = outside
    await press(texts.account_leave_button)
    expect(posts().map(([url]) => url)).toEqual(['./api/account/leave'])
    expect(wrapper.find('form').exists()).toBe(true)
    expect(wrapper.emitted('changed')).toHaveLength(1)
  })
})

describe('requests', () => {
  it('that fail are shown until one works', async () => {
    await show(inside)
    fetch.mockRejectedValueOnce(new TypeError('no network'))
    await vi.advanceTimersByTimeAsync(5000)
    expect(wrapper.get('[role="alert"]').text()).toBe(texts.account_unanswered)
    await vi.advanceTimersByTimeAsync(5000)
    expect(wrapper.get('[role="alert"]').text()).toBe('')
  })

  it('that change something and fail are shown', async () => {
    await show(joining('looking'))
    fetch.mockRejectedValueOnce(new TypeError('no network'))
    await press(en._common.cancel)
    expect(wrapper.get('[role="alert"]').text()).toBe(texts.account_error_failed)
  })

  it('that failed are forgotten when the account goes on', async () => {
    await show(joining('looking'))
    fetch.mockRejectedValueOnce(new TypeError('no network'))
    await press(en._common.cancel)
    host = joining('compare', { digits: '012345' })
    await vi.advanceTimersByTimeAsync(1000)
    expect(wrapper.get('[role="alert"]').text()).toBe('')
  })

  it('that changed something but lost their answer are no error', async () => {
    await show(inside)
    await press(texts.account_leave_button)
    host = outside
    fetch.mockRejectedValueOnce(new TypeError('no network'))
    await press(texts.account_leave_button)
    expect(wrapper.find('form').exists()).toBe(true)
    expect(wrapper.get('[role="alert"]').text()).toBe('')
  })

  it('that left the account never show the computer in it again', async () => {
    await show(inside)
    await press(texts.account_leave_button)
    fetch.mockResolvedValueOnce(answer({ status: true })).mockRejectedValueOnce(new TypeError('no network'))
    await press(texts.account_leave_button)
    expect(wrapper.text()).not.toContain(texts.account_joined)
    expect(wrapper.get('[role="alert"]').text()).toBe(texts.account_unanswered)
  })

  it('keep the question until they end', async () => {
    await show(inside)
    await press(texts.account_leave_button)
    let late
    fetch.mockReturnValueOnce(new Promise(resolve => { late = resolve }))
    await press(texts.account_leave_button)
    await press(en._common.cancel)
    expect(wrapper.text()).toContain(texts.account_leave)
    expect(button(texts.account_leave_button).attributes('aria-disabled')).toBe('true')
    host = outside
    late(answer({ status: true }))
    await flushPromises()
    expect(wrapper.find('form').exists()).toBe(true)
  })

  it('end by themselves', async () => {
    await show(joining('looking'))
    await press(en._common.cancel)
    for (const [, options] of fetch.mock.calls) {
      expect(options.signal).toBeInstanceOf(AbortSignal)
    }
  })

  it('are not sent twice by a second click', async () => {
    await show(joining('compare', { digits: '012345' }))
    button(texts.account_same).trigger('click')
    await press(texts.account_same)
    expect(posts()).toHaveLength(1)
  })

  it('from before a change don\'t replace what came after it', async () => {
    await show(joining('looking'))
    let late
    fetch.mockReturnValueOnce(new Promise(resolve => { late = resolve }))
    await vi.advanceTimersByTimeAsync(1000)
    host = outside
    await press(en._common.cancel)
    late(answer(joining('looking')))
    await flushPromises()
    expect(wrapper.text()).toContain(texts.account_idle)
  })

  it('repeat only while the page is visible', async () => {
    await show(inside)
    await vi.advanceTimersByTimeAsync(5000)
    expect(reads()).toBe(2)
    await setHidden(true)
    await vi.advanceTimersByTimeAsync(60000)
    expect(reads()).toBe(2)
    await setHidden(false)
    expect(reads()).toBe(3)
  })

  it('go on in a hidden page while joining', async () => {
    await show(joining('looking'))
    await setHidden(true)
    await vi.advanceTimersByTimeAsync(3000)
    expect(reads()).toBe(4)
  })

  it.each([['between two requests', false], ['during a request', true]])('stop with the page, %s', async (_when, during) => {
    await show(joining('looking'))
    let late
    if (during) {
      fetch.mockReturnValueOnce(new Promise(resolve => { late = resolve }))
      await vi.advanceTimersByTimeAsync(1000)
    }
    const sent = fetch.mock.calls.length
    wrapper.unmount()
    late?.(answer(host))
    await vi.advanceTimersByTimeAsync(60000)
    document.dispatchEvent(new Event('visibilitychange'))
    expect(fetch).toHaveBeenCalledTimes(sent)
  })
})

it('has every text in Brazilian Portuguese', () => {
  const own = messages => Object.keys(messages.remote_ultra).filter(key => key.startsWith('account'))
  expect(own(portuguese)).toEqual(own(en))
})
