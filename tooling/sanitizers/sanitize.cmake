# Builds the host and its dependencies with a sanitizer: cmake -DCMAKE_PROJECT_Sunshine_INCLUDE=<this file> -DSANITIZER=address,undefined
# After every other flag, so these win over the -O0 and the coverage of the tests.
add_compile_options(-fsanitize=${SANITIZER} -fno-omit-frame-pointer -O1 -g1 -fno-profile-arcs -fno-test-coverage)
add_link_options(-fsanitize=${SANITIZER})
if(SANITIZER MATCHES address)
    add_compile_options(-fsanitize-recover=address)
    add_compile_definitions(_GLIBCXX_ASSERTIONS)
endif()
