; Déplacements sur des routes - domaine de test de gagent_splanner.
; (road ?a ?b) est statique : aucune action ne le modifie.
(define (domain travel)
  (:requirements :strips)
  (:predicates (at ?x) (road ?a ?b) (seen ?x))

  (:action move
    :parameters (?from ?to)
    :precondition (and (at ?from) (road ?from ?to))
    :effect (and (at ?to) (not (at ?from))))

  (:action look
    :parameters (?x)
    :precondition (at ?x)
    :effect (seen ?x)))
