const test = require('brittle')
const tcpCat = require('.')

// Skeleton check: the native addon loads and the API is in place.
// Behaviour tests come in STEP_BY_STEP.md step 6.
test('module loads and exports tcpCat', (t) => {
  t.is(typeof tcpCat, 'function')
})
