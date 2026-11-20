; Trois blocs posés sur la table ; but : a sur b, b sur c.
(define (problem tour-abc)
  (:domain blocks)
  (:objects a b c)
  (:init (ontable a) (ontable b) (ontable c) (clear a) (clear b) (clear c) (handempty))
  (:goal (and (on a b) (on b c))))
