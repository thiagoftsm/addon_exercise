// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Thiago Marques

// Mutation check: tests the tests.
//
// Each mutation plants one known bug in a temporary copy of the package, then
// runs test.js against that copy. The test suite must fail for every
// mutation ("killed"). A mutation that still passes ("survived") is a bug the
// tests cannot see.
//
//   npm run build            # the JS mutations reuse ./prebuilds
//   npm run test:mutation    # JS and C mutations
//   bare mutation.js --js    # JS mutations only (no rebuilds, faster)
//
// C mutations rebuild the addon in the temporary copy with bare-make, so they
// take longer. The repository itself is never modified.

const env = require('bare-env')
const fs = require('bare-fs')
const os = require('bare-os')
const path = require('bare-path')
const { spawn } = require('bare-subprocess')

const ROOT = __dirname
const BARE = Bare.argv[0]
const BIN = path.join(ROOT, 'node_modules', '.bin')
const TEST_TIMEOUT = 120000

// Files copied into every mutant. node_modules (and, for JS mutants, the
// prebuilt addon) are symlinked instead.
const JS_FILES = ['package.json', 'index.js', 'binding.js', 'test.js']
const C_FILES = [
  'CMakeLists.txt',
  'binding.c',
  'adde_core.c',
  'adde_core.h',
  'addon_exercise.c',
  'addon_exercise.h'
]

// Each mutation replaces `from` with `to` in `file`. `from` must appear
// exactly once, so a refactor that moves or duplicates the code makes the
// runner fail loudly instead of silently testing nothing.
const MUTATIONS = [
  {
    name: 'half-close off by default',
    file: 'index.js',
    from: 'const DEFAULT_HALF_CLOSE = true',
    to: 'const DEFAULT_HALF_CLOSE = false'
  },
  {
    name: 'halfClose option ignored',
    file: 'index.js',
    from: '      halfClose,\n',
    to: '      DEFAULT_HALF_CLOSE,\n'
  },
  {
    name: 'timeout option ignored',
    file: 'index.js',
    from: '      timeout,\n',
    to: '      DEFAULT_TIMEOUT,\n'
  },
  {
    name: 'chunks joined in reverse order',
    file: 'index.js',
    from: 'this.chunks.push(Buffer.from(chunk))',
    to: 'this.chunks.unshift(Buffer.from(chunk))'
  },
  {
    name: 'reply dropped on success',
    file: 'index.js',
    from: 'this.resolve(Buffer.concat(this.chunks))',
    to: 'this.resolve(Buffer.alloc(0))'
  },
  {
    name: 'err.address not set',
    file: 'index.js',
    from: 'err.address = this.host',
    to: 'err.address = undefined'
  },
  {
    name: 'err.port not set',
    file: 'index.js',
    from: 'err.port = this.port',
    to: 'err.port = undefined'
  },
  {
    name: 'string encoded as latin1',
    file: 'index.js',
    from: "Buffer.from(data, 'utf8')",
    to: "Buffer.from(data, 'latin1')"
  },
  {
    name: 'typed array offset ignored',
    file: 'index.js',
    from: 'Buffer.from(data.buffer, data.byteOffset, data.byteLength)',
    to: 'Buffer.from(data.buffer, 0, data.byteLength)'
  },
  {
    name: 'idle timer not restarted on data',
    file: 'adde_core.c',
    from: '  if (nread > 0) {\n    adde__arm_timer(cat);\n',
    to: '  if (nread > 0) {\n'
  },
  {
    name: 'read error reported as success',
    file: 'adde_core.c',
    from: '    adde__finish(cat, (int) nread);',
    to: '    adde__finish(cat, 0);'
  },
  {
    name: 'never half-closes',
    file: 'adde_core.c',
    from: '  cat->flags = flags;',
    to: '  cat->flags = flags & ~(unsigned int) ADDE_HALF_CLOSE;'
  },
  {
    name: 'teardown does not abort requests',
    file: 'binding.c',
    from: '  req->exiting = true;\n\n  adde_abort(&req->cat);',
    to: '  req->exiting = true;\n\n  (void) 0;'
  },
  {
    name: 'teardown still calls into JS',
    file: 'binding.c',
    from: '  req->exiting = true;\n',
    to: '  req->exiting = false;\n'
  },
  {
    name: 'payload sent from the caller buffer, not a copy',
    file: 'binding.c',
    from: '    req->payload,\n    data_len,',
    to: '    (char *) data,\n    data_len,'
  }
]

main().catch((err) => {
  console.error(err)
  Bare.exitCode = 2
})

/**
 * Runs every selected mutation and prints a summary. Sets the exit code to 1
 * if any mutation survived.
 */
async function main() {
  const jsOnly = Bare.argv.includes('--js')
  const selected = MUTATIONS.filter((m) => !jsOnly || isJs(m))

  if (selected.some(isJs) && !fs.existsSync(path.join(ROOT, 'prebuilds'))) {
    throw new Error('prebuilds/ not found: run `npm run build` first')
  }

  const survivors = []

  for (const mutation of selected) {
    const start = Date.now()
    const { result, reasons } = await runMutation(mutation)
    const seconds = ((Date.now() - start) / 1000).toFixed(1)

    console.log(`${result.padEnd(9)} ${mutation.name} (${seconds} s)`)
    for (const reason of reasons) console.log(`            ${reason}`)

    if (result !== 'killed') survivors.push(mutation.name)
  }

  const killed = selected.length - survivors.length
  console.log(`\n${killed}/${selected.length} mutations killed`)

  if (survivors.length > 0) Bare.exitCode = 1
}

/**
 * Builds one mutant in a temporary directory and runs the test suite on it.
 *
 * @param {object} mutation entry from MUTATIONS
 * @returns {Promise<{result: 'killed' | 'survived', reasons: string[]}>}
 *   `reasons` names the tests that failed, i.e. what caught the mutation.
 */
async function runMutation(mutation) {
  const dir = fs.mkdtempSync(path.join(os.tmpdir(), 'tcpcat-mutant-'))

  try {
    const files = isJs(mutation) ? JS_FILES : [...JS_FILES, ...C_FILES]
    for (const file of files) {
      fs.copyFileSync(path.join(ROOT, file), path.join(dir, file))
    }

    fs.symlinkSync(
      path.join(ROOT, 'node_modules'),
      path.join(dir, 'node_modules')
    )

    applyMutation(path.join(dir, mutation.file), mutation)

    if (isJs(mutation)) {
      fs.symlinkSync(path.join(ROOT, 'prebuilds'), path.join(dir, 'prebuilds'))
    } else {
      // A mutant that no longer compiles is a broken mutation, not a result.
      // bare-make runs through its npm launcher, which needs `bare` on PATH.
      const make = path.join(BIN, 'bare-make')
      for (const step of ['generate', 'build', 'install']) {
        const { code, output } = await run(make, [step], dir, TEST_TIMEOUT)
        if (code !== 0) {
          const tail = output.trim().split('\n').slice(-10).join('\n')
          throw new Error(`${mutation.name}: bare-make ${step} failed\n${tail}`)
        }
      }
    }

    const test = path.join(dir, 'test.js')
    const { code, output, timedOut } = await run(
      BARE,
      [test],
      dir,
      TEST_TIMEOUT
    )

    if (code === 0) return { result: 'survived', reasons: [] }

    return { result: 'killed', reasons: failures(output, timedOut) }
  } finally {
    fs.rmSync(dir, { recursive: true, force: true })
  }
}

/**
 * Applies a mutation to a file in place.
 *
 * @param {string} file path of the copied file
 * @param {object} mutation entry from MUTATIONS
 */
function applyMutation(file, mutation) {
  const source = fs.readFileSync(file, 'utf8')
  const count = source.split(mutation.from).length - 1

  if (count !== 1) {
    throw new Error(
      `${mutation.name}: expected the target text once in ${mutation.file}, found it ${count} times`
    )
  }

  fs.writeFileSync(
    file,
    source.replace(mutation.from, () => mutation.to)
  )
}

/**
 * Picks out what made a test run fail: the names of the failing brittle
 * tests, or, if the run stopped early, the uncaught error that stopped it.
 *
 * @param {string} output combined stdout and stderr of the test run
 * @param {boolean} timedOut whether the run was killed for taking too long
 * @returns {string[]}
 */
function failures(output, timedOut) {
  const reasons = []

  for (const line of output.split('\n')) {
    const match = line.match(/^not ok \d+ - (.*?)(?: # time = .*)?$/)
    if (match) reasons.push(`failed: ${match[1]}`)
  }

  if (reasons.length === 0) {
    const uncaught = output.split('\n').find((l) => l.startsWith('Uncaught'))
    if (uncaught) reasons.push(`run stopped: ${uncaught}`)
  }

  if (timedOut) reasons.push('run killed after timing out')

  return reasons
}

/**
 * Runs a program with node_modules/.bin on PATH and waits for it to exit.
 * A run that takes longer than `timeout` is killed and counts as a failure.
 *
 * @param {string} file program to run
 * @param {string[]} args its arguments
 * @param {string} cwd working directory
 * @param {number} timeout milliseconds
 * @returns {Promise<{code: number, output: string, timedOut: boolean}>}
 */
function run(file, args, cwd, timeout) {
  return new Promise((resolve) => {
    const PATH = BIN + path.delimiter + (env.PATH || '')
    const child = spawn(file, args, {
      cwd,
      stdio: ['ignore', 'pipe', 'pipe'],
      env: { ...env, PATH }
    })

    const output = []
    child.stdout.on('data', (data) => output.push(data))
    child.stderr.on('data', (data) => output.push(data))

    let timedOut = false
    const timer = setTimeout(() => {
      timedOut = true
      child.kill()
    }, timeout)

    child.on('close', (exitCode) => {
      clearTimeout(timer)
      resolve({
        code: exitCode === null ? 1 : exitCode,
        output: Buffer.concat(output).toString(),
        timedOut
      })
    })
  })
}

/**
 * @param {object} mutation entry from MUTATIONS
 * @returns {boolean} whether the mutation only touches JavaScript
 */
function isJs(mutation) {
  return mutation.file.endsWith('.js')
}
