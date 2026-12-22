# Star catalogue

`hyg.stars.json` is made from the **HYG Database, version 4.1**, by David Nash (Astronomy
Nexus): <https://github.com/astronexus/HYG-Database>. It combines the Hipparcos, Yale Bright
Star and Gliese catalogues.

- **Licence:** [Creative Commons Attribution-ShareAlike 4.0 International](https://creativecommons.org/licenses/by-sa/4.0/).
  `hyg.stars.json` is under the same licence: if you share it, or something made from it, keep
  this credit and the licence. This applies to the file, not to the engine or to programs that
  read it.
- **Changes made:** only stars of magnitude 6.5 or brighter are kept, without the Sun; of each,
  only its right ascension and declination (J2000, degrees), its magnitude and its B−V colour,
  rounded. Stars with no measured colour are given 0.65. `tools/astro/make_stars.py` does this.
