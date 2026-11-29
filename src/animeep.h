#ifndef NV_ANIMEEP_H
#define NV_ANIMEEP_H

// KITSU EPISODES SAVED AS SEASONS (LG C1 fork, 29/11).
//
// Some apps that sync to the Nuvio account save an anime episode played from
// a Kitsu-based addon by splitting its video id "kitsu:<anime>:<episode>" as
// if it were "<show>:<season>:<episode>". The account then holds
// "tt43691353 S50743E4" (Overgeared) or "kitsu:50497 S50497E2": the season is
// the Kitsu anime id, and the episode is numbered inside that Kitsu entry.
// Taken as-is, such a row won the series' Continue Watching card, had no next
// episode, and the show disappeared from the row.
//
// This module translates those rows with the Kitsu catalog
// (anime-kitsu.strem.fun /meta/series/kitsu:<id>.json): every video there has
// imdb_id, imdbSeason and imdbEpisode. A row is only translated when the Kitsu
// entry is confirmed to be the same show (its imdb_id equals the row's
// content id, or the content id is that kitsu id), so a real season numbered
// by year (2024) is never touched. Answers are cached on disk.

// Fixes (*temporada, *episodio) of `contentId` in place.
//  1  the row was a Kitsu episode and now has the show's own season/episode
//  0  nothing to do (normal season, or confirmed not to be a Kitsu id)
// -1  looks like a Kitsu id and the answer is not known yet: the lookup runs
//     in the background; leave the row out for now (it comes back fixed on
//     the next rebuild, which is requested when the answer arrives).
int animeep_corrigir(const char *contentId, int *temporada, int *episodio);

// Called (from the lookup thread) after new answers arrive.
void animeep_ao_resolver(void (*cb)(void));

#endif
