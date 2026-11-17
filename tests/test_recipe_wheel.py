"""Recipe wheel runs the original bounded setter/clamp and mapping without confirmation."""
import unittest
import test_recipe_cancel as source

class RecipeWheelDesktop(source.RecipeCancelDesktop):
    fixture_name='recipe_wheel_fixture.cpp'

class FixtureSeamGuard(unittest.TestCase):
    def test_checked_replacement_rejects_missing_or_duplicate(self):
        self.assertEqual(source.replace_once('abc','b','x'),'axc')
        for text in ('ac','abbc'):
            with self.assertRaises(ValueError):source.replace_once(text,'b','x')

if __name__=='__main__':unittest.main()
