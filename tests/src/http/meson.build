# The checks of a request and the thread of libcurl, against a server of the test on 127.0.0.1;
# without libcurl only the checks run
test('http_worker', executable('http_worker', 'http_worker.c',
                               '../../../src/plugins/http/http-curl.c',
                               '../../../src/plugins/http/http-request.c',
                               '../../../src/plugins/http/http-worker.c',
                               dependencies: [glib_dep, screen_deps, dependency('threads')]),
     suite: 'src/http')
# the plugin loads only when the program gives it every function it calls
if module_symbols_sh.found()
  test('module_symbols_http', module_symbols_sh, args: [bluerig, http_module], suite: 'src/http')
endif
