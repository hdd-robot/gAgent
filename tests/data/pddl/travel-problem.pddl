; Routes a -> b -> c ; but : arriver en c.
(define (problem trajet)
  (:domain travel)
  (:objects a b c)
  (:init (at a) (road a b) (road b c))
  (:goal (at c)))
