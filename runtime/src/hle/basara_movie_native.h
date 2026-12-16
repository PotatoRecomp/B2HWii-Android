#pragma once

// Native Sofdec decoding (hle/basara_movie_native.cpp): the movie decoder's hottest pieces in host code, bit-exact
// with the translated originals. Install, once at startup after network and lockstep play are decided and before
// guest code runs, routes the decoder's indirect calls to them; in network or lockstep play, or with
// BASARA_MOVIE_NATIVE=0, it does nothing and the translated decoder runs. BASARA_MOVIE_COMPARE=1 runs both.
namespace BasaraMovieNative {
void Install();
} // namespace BasaraMovieNative
