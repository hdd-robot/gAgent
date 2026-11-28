# Figures TikZ de la documentation (fr et en).
#   make          compile toutes les figures en SVG : doc/figures/fr (doc française)
#                 et doc/en/figures (doc anglaise)
#   make clean    supprime les SVG
# Prérequis : pdflatex (TeX Live, paquets pgf, helvet, beramono) et pdftocairo.
SRC   := $(filter-out src/common.tex,$(wildcard src/*.tex))
NAMES := $(notdir $(SRC:.tex=))
OUT_fr := fr
OUT_en := ../en/figures
SVG   := $(foreach l,fr en,$(addprefix $(OUT_$(l))/,$(addsuffix .svg,$(NAMES))))
TMP   := .build

all: $(SVG)

define rule
$(OUT_$(1))/%.svg: src/%.tex src/common.tex
	@mkdir -p $(OUT_$(1)) $(TMP)
	@cd src && pdflatex -interaction=nonstopmode -halt-on-error \
	  -output-directory=../$(TMP) -jobname=$$*-$(1) \
	  "\def\figlang{$(1)}\input{$$*.tex}" > /dev/null \
	  || { tail -20 ../$(TMP)/$$*-$(1).log; exit 1; }
	@pdftocairo -svg $(TMP)/$$*-$(1).pdf $$@
	@echo "  $$@"
endef
$(foreach l,fr en,$(eval $(call rule,$(l))))

clean:
	rm -rf $(OUT_fr) $(OUT_en) $(TMP)

.PHONY: all clean
